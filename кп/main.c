#define _POSIX_C_SOURCE 200809L
#include <json-c/json.h>
#include <errno.h>
#include <signal.h>
#include <semaphore.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    char *name;
    int capacity;
    sem_t sem;
} Semaphore;

typedef struct {
    int id;
    int *deps;
    size_t dep_count;
    char **argv;
    size_t argc;
    char *sem_name;
    int sem_index;
    pid_t pid;
    int state; // 0 — ожидает, 1 — выполняется, 2 — успех,
    // 3 — ошибка, 4 — пропущена или остановлена
} Job;

static Job *jobs;
static size_t job_count;
static Semaphore *semaphores;
static size_t semaphore_count;
static int max_parallel = 1;
static volatile sig_atomic_t interrupted = 0;
static int **children;
static size_t *child_count;

static void on_signal(int sig) {
    (void)sig;
    interrupted = 1;
}

static void install_signal_handlers(void) {
    struct sigaction sa = {.sa_handler = on_signal};
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) < 0 || sigaction(SIGTERM, &sa, NULL) < 0)
        die("sigaction");
}

static void die(const char *msg) {
    fprintf(stderr, "Ошибка: %s.\n", msg);
    exit(EXIT_FAILURE);
}

static struct json_object *required(struct json_object *obj, const char *key) {
    struct json_object *v = NULL;
    if (!json_object_object_get_ex(obj, key, &v)) {
        fprintf(stderr, "Ошибка: отсутствует поле '%s'.\n", key);
        exit(EXIT_FAILURE);
    }
    return v;
}

static int find_job(int id) {
    for (size_t i = 0; i < job_count; i++) if (jobs[i].id == id) return (int)i;
    return -1;
}

static int find_semaphore(const char *name) {
    for (size_t i = 0; i < semaphore_count; i++)
        if (strcmp(semaphores[i].name, name) == 0) return (int)i;
    return -1;
}

static void load_config(const char *path) {
    struct json_object *root = json_object_from_file(path);
    if (!root) die("не удалось прочитать JSON-конфигурацию");

    struct json_object *mp = required(root, "max_parallel");
    max_parallel = json_object_get_int(mp);
    if (max_parallel < 1) die("max_parallel должен быть больше нуля");

    struct json_object *sem_obj = required(root, "semaphores");
    semaphore_count = json_object_object_length(sem_obj);
    semaphores = calloc(semaphore_count ? semaphore_count : 1, sizeof(*semaphores));
    if (!semaphores) die("недостаточно памяти");
    size_t si = 0;
    json_object_object_foreach(sem_obj, key, val) {
        int cap = json_object_get_int(val);
        if (cap < 1) die("степень семафора должна быть больше нуля");
        semaphores[si].name = strdup(key);
        semaphores[si].capacity = cap;
        if (!semaphores[si].name || sem_init(&semaphores[si].sem, 0, (unsigned int)cap) != 0)
            die("не удалось инициализировать семафор");
        si++;
    }

    struct json_object *ja = required(root, "jobs");
    if (!json_object_is_type(ja, json_type_array)) die("jobs должен быть массивом");
    job_count = json_object_array_length(ja);
    if (job_count == 0) die("список jobs пуст");
    jobs = calloc(job_count, sizeof(*jobs));
    if (!jobs) die("недостаточно памяти");

    for (size_t i = 0; i < job_count; i++) {
        struct json_object *jo = json_object_array_get_idx(ja, i);
        Job *j = &jobs[i];
        j->sem_index = -1;
        j->pid = -1;
        j->state = 0;
        j->id = json_object_get_int(required(jo, "id"));
        for (size_t k = 0; k < i; k++) if (jobs[k].id == j->id) die("идентификаторы задач должны быть уникальны");

        struct json_object *deps = required(jo, "depends_on");
        if (!json_object_is_type(deps, json_type_array)) die("depends_on должен быть массивом");
        j->dep_count = json_object_array_length(deps);
        j->deps = calloc(j->dep_count ? j->dep_count : 1, sizeof(int));
        if (!j->deps) die("недостаточно памяти");
        for (size_t d = 0; d < j->dep_count; d++) {
            int dep = json_object_get_int(json_object_array_get_idx(deps, d));
            if (dep == j->id) die("задача не может зависеть от самой себя");
            j->deps[d] = dep;
        }

        struct json_object *cmd = required(jo, "command");
        if (!json_object_is_type(cmd, json_type_array) || json_object_array_length(cmd) == 0)
            die("command должен быть непустым массивом аргументов");
        j->argc = json_object_array_length(cmd);
        j->argv = calloc(j->argc + 1, sizeof(char *));
        if (!j->argv) die("недостаточно памяти");
        for (size_t a = 0; a < j->argc; a++) {
            const char *s = json_object_get_string(json_object_array_get_idx(cmd, a));
            if (!s) die("все элементы command должны быть строками");
            j->argv[a] = strdup(s);
            if (!j->argv[a]) die("недостаточно памяти");
        }
        struct json_object *sn = NULL;
        if (json_object_object_get_ex(jo, "semaphore", &sn) && !json_object_is_type(sn, json_type_null)) {
            const char *name = json_object_get_string(sn);
            if (!name) die("semaphore должен быть строкой");
            j->sem_name = strdup(name);
            j->sem_index = find_semaphore(name);
            if (j->sem_index < 0) die("задача ссылается на неизвестный семафор");
        }
    }
    json_object_put(root);
}

static void build_children(void) {
    children = calloc(job_count, sizeof(*children));
    child_count = calloc(job_count, sizeof(*child_count));
    if (!children || !child_count) die("недостаточно памяти для обратного графа");

    for (size_t i = 0; i < job_count; i++) {
        for (size_t d = 0; d < jobs[i].dep_count; d++) {
            int p = find_job(jobs[i].deps[d]);
            if (p < 0) die("зависимость ссылается на несуществующую задачу");
            int *tmp = realloc(children[p], (child_count[p] + 1) * sizeof(int));
            if (!tmp) die("недостаточно памяти для обратного графа");
            children[p] = tmp;
            children[p][child_count[p]++] = (int)i;
        }
    }
}

static void validate_graph(void) {
    build_children();

    int *indegree = calloc(job_count, sizeof(int));
    bool *seen = calloc(job_count, sizeof(bool));
    size_t *queue = calloc(job_count, sizeof(size_t));
    if (!indegree || !seen || !queue) die("недостаточно памяти для проверки графа");

    size_t starts = 0, ends = 0;
    for (size_t i = 0; i < job_count; i++) {
        indegree[i] = (int)jobs[i].dep_count;
        if (jobs[i].dep_count == 0) starts++;
        if (child_count[i] == 0) ends++;
    }
    if (starts == 0 || ends == 0) die("граф должен иметь стартовые и завершающие задачи");

    size_t head = 0, tail = 0;
    for (size_t i = 0; i < job_count; i++)
        if (indegree[i] == 0) queue[tail++] = i;
    size_t visited = 0;
    while (head < tail) {
        size_t u = queue[head++];
        visited++;
        for (size_t c = 0; c < child_count[u]; c++) {
            size_t v = (size_t)children[u][c];
            if (--indegree[v] == 0) queue[tail++] = v;
        }
    }
    if (visited != job_count) die("в DAG обнаружен цикл");

    head = 0; tail = 0;
    queue[tail++] = 0;
    seen[0] = true;
    while (head < tail) {
        size_t u = queue[head++];
        for (size_t d = 0; d < jobs[u].dep_count; d++) {
            int p = find_job(jobs[u].deps[d]);
            if (p >= 0 && !seen[p]) { seen[p] = true; queue[tail++] = (size_t)p; }
        }
        for (size_t c = 0; c < child_count[u]; c++) {
            size_t v = (size_t)children[u][c];
            if (!seen[v]) { seen[v] = true; queue[tail++] = v; }
        }
    }
    for (size_t i = 0; i < job_count; i++) if (!seen[i]) die("граф содержит более одной компоненты связности");

    free(indegree);
    free(seen);
    free(queue);
    printf("Проверка DAG пройдена: %zu задач, стартовых: %zu, завершающих: %zu.\n", job_count, starts, ends);
}

static bool dependencies_succeeded(const Job *j) {
    for (size_t d = 0; d < j->dep_count; d++) {
        int idx = find_job(j->deps[d]);
        if (idx < 0 || jobs[idx].state != 2) return false;
    }
    return true;
}

static bool dependencies_failed(const Job *j) {
    for (size_t d = 0; d < j->dep_count; d++) {
        int idx = find_job(j->deps[d]);
        if (idx >= 0 && (jobs[idx].state == 3 || jobs[idx].state == 4)) return true;
    }
    return false;
}

static int running_count(void) {
    int n = 0;
    for (size_t i = 0; i < job_count; i++) if (jobs[i].state == 1) n++;
    return n;
}

static void stop_running_jobs(void) {
    for (size_t i = 0; i < job_count; i++) {
        if (jobs[i].state == 1 && jobs[i].pid > 0) {
            if (kill(-jobs[i].pid, SIGTERM) < 0) {
                if (errno == ESRCH) kill(jobs[i].pid, SIGTERM);
                else perror("kill(SIGTERM)");
            }
        }
    }
    struct timespec ts = {.tv_sec = 0, .tv_nsec = 200000000};
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR) {}

    for (size_t i = 0; i < job_count; i++) {
        if (jobs[i].state == 1 && jobs[i].pid > 0) {
            if (kill(-jobs[i].pid, SIGKILL) < 0) {
                if (errno == ESRCH) kill(jobs[i].pid, SIGKILL);
                else perror("kill(SIGKILL)");
            }
            while (waitpid(jobs[i].pid, NULL, 0) < 0 && errno == EINTR) {}
            if (jobs[i].sem_index >= 0) sem_post(&semaphores[jobs[i].sem_index].sem);
            jobs[i].state = 4;
            printf("Задача %d остановлена.\n", jobs[i].id);
        }
    }
}

static bool launch_job(Job *j) {
    if (j->sem_index >= 0) {
        if (sem_trywait(&semaphores[j->sem_index].sem) != 0) {
            if (errno == EAGAIN) return false;
            perror("sem_trywait");
            exit(EXIT_FAILURE);
        }
    }
    pid_t pid = fork();
    if (pid < 0) {
        if (j->sem_index >= 0) sem_post(&semaphores[j->sem_index].sem);
        perror("fork");
        return false;
    }
    if (pid == 0) {
        setpgid(0, 0);
        execvp(j->argv[0], j->argv);
        perror(j->argv[0]);
        _exit(127);
    }
    if (setpgid(pid, pid) < 0 && errno != EACCES && errno != ESRCH) {
        perror("setpgid");
        kill(pid, SIGTERM);
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        if (j->sem_index >= 0) sem_post(&semaphores[j->sem_index].sem);
        return false;
    }
    j->pid = pid;
    j->state = 1;
    printf("Запущена задача %d (PID %ld).\n", j->id, (long)pid);
    return true;
}

static int run_scheduler(void) {
    size_t completed = 0;
    bool failed = false;
    while (completed < job_count && !interrupted) {
        bool launched_any = false;
        if (!failed && running_count() < max_parallel) {
            for (size_t i = 0; i < job_count && running_count() < max_parallel; i++) {
                Job *j = &jobs[i];
                if (j->state != 0) continue;
                if (dependencies_failed(j)) { j->state = 4; completed++; continue; }
                if (!dependencies_succeeded(j)) continue;
                if (launch_job(j)) launched_any = true;
            }
        }
        bool reaped = false;
        for (size_t i = 0; i < job_count; i++) {
            Job *j = &jobs[i];
            if (j->state != 1) continue;
            int status = 0;
            pid_t r = waitpid(j->pid, &status, WNOHANG);
            if (r == 0) continue;
            if (r < 0) {
                if (errno == EINTR) continue;
                perror("waitpid");
                failed = true;
                continue;
            }
            reaped = true;
            completed++;
            bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            j->state = ok ? 2 : 3;
            if (j->sem_index >= 0) sem_post(&semaphores[j->sem_index].sem);
            printf("Задача %d: %s.\n", j->id, ok ? "успешно завершена" : "ОШИБКА");
            if (!ok) failed = true;
        }
        if (failed || interrupted) {
            stop_running_jobs();
            for (size_t i = 0; i < job_count; i++)
                if (jobs[i].state == 0) {
                    jobs[i].state = 4;
                    completed++;
                }
            break;
        }
        if (!launched_any && !reaped) {
            bool ready_job = false;
            for (size_t i = 0; i < job_count; i++) {
                if (jobs[i].state == 0 && dependencies_succeeded(&jobs[i])) {
                    ready_job = true;
                    break;
                }
            }
            if (!ready_job && running_count() == 0 && completed < job_count)
                die("планировщик застрял: проверьте зависимости и конфигурацию.");
            struct timespec ts = {.tv_sec = 0, .tv_nsec = 10000000};
            while (nanosleep(&ts, &ts) < 0 && errno == EINTR && !interrupted) {}
        }
    }
    if (interrupted) { fprintf(stderr, "Выполнение прервано сигналом.\n"); return 1; }
    if (failed) { fprintf(stderr, "DAG остановлен из-за ошибки одной из задач.\n"); return 1; }
    printf("Все задачи успешно завершены.\n");
    return 0;
}

static void cleanup(void) {
    for (size_t i = 0; i < semaphore_count; i++) {
        sem_destroy(&semaphores[i].sem);
        free(semaphores[i].name);
    }
    for (size_t i = 0; i < job_count; i++) {
        free(jobs[i].deps);
        for (size_t a = 0; a < jobs[i].argc; a++) free(jobs[i].argv[a]);
        free(jobs[i].argv);
        free(jobs[i].sem_name);
    }
    if (children) {
        for (size_t i = 0; i < job_count; i++) free(children[i]);
        free(children);
    }
    free(child_count);
    free(semaphores);
    free(jobs);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "Использование: %s config.json\n", argv[0]);
        return EXIT_FAILURE;
    }
    install_signal_handlers();
    load_config(argv[1]);
    validate_graph();
    int result = run_scheduler();
    cleanup();
    return result ? EXIT_FAILURE : EXIT_SUCCESS;
}