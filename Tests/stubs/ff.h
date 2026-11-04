// tests/stubs/ff.h
// Stands for FatFs when a module of FlySight/ is built on the host: the files live in memory,
// in test_files.c.
#ifndef FF_STUB_H
#define FF_STUB_H

#include <stddef.h>

typedef char TCHAR;
typedef unsigned char BYTE;
typedef unsigned int UINT;

typedef enum {
    FR_OK = 0,
    FR_NO_FILE = 4
} FRESULT;

#define FA_READ          0x01
#define FA_WRITE         0x02
#define FA_CREATE_ALWAYS 0x08

typedef struct {
    int    index;   // into the files of test_files.c
    size_t pos;
} FIL;

FRESULT f_open(FIL *fp, const TCHAR *path, BYTE mode);
FRESULT f_close(FIL *fp);
TCHAR *f_gets(TCHAR *buff, int len, FIL *fp);
int f_puts(const TCHAR *str, FIL *fp);
int f_eof(FIL *fp);

#endif
