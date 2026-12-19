## Сборка
```sh
gcc -std=c11 -Wall -Wextra -Wpedantic main.c -o main $(pkg-config --cflags --libs json-c)
```
## Запуск
```sh
./main config.json
```
