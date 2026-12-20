#ifndef KIRA_PROGS_H
#define KIRA_PROGS_H
#include <stddef.h>
#include <stdint.h>

/* Запуск программ из файловой системы: /bin/<имя> -> SHA-256 -> иммунная проверка по манифесту сборки -> ELF -> процесс Ring 3.
   Диск трогает только основной поток ядра: другие контексты (дисплей) вызывают prog_request, а prog_poll выполняет запрос. */

int  prog_run(const char* name);        /* pid (>0) или отрицательный код: -1 нет файла/ошибка, -2 отказ иммунитета, -3 не принят как ELF */
void prog_request(const char* name);
/* Queue a launch with an exact grant file and internal runtime arguments; -1 if not queued. */
int prog_request_file_args(const char* name, const char* file, const char* args);
/* Trusted console launch: one operator-selected /data file, no guest pathname. */
int prog_request_wasm_data(const char* module, const char* data_path);
int  prog_run_args(const char* name, const char* args);   /* запуск с аргументами (run имя аргументы) */
void prog_request_file(const char* name, const char* file);   /* программа с правом читать файл file */    /* из любого потока: запуск будет выполнен в prog_poll */
int  prog_run_local(const char* file);  /* runlocal: /data/kcc/<файл> как local-<имя> без прав (явная команда пользователя) */
int  prog_run_local_image(const char* file, uint8_t* image, size_t size);   /* уже проверенный образ (build run), без повторного чтения файла */
void prog_poll(void);                   /* основной цикл ядра */
void prog_list(void);                   /* /bin с вердиктом доверия */

#endif
