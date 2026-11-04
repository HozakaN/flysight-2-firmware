// tests/test_files.c
// The files of stubs/ff.h, in memory.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stubs/ff.h"

#define MAX_FILES 4
#define MAX_SIZE  32768

static char names[MAX_FILES][32];
static char contents[MAX_FILES][MAX_SIZE];
static size_t sizes[MAX_FILES];
static int count;

void test_files_reset(void)
{
    count = 0;
}

void test_files_set(const char *name, const char *text)
{
    int i;
    for (i = 0; i < count && strcmp(names[i], name); ++i) ;
    if (i == count) {
        ++count;
        strncpy(names[i], name, sizeof(names[i]) - 1);
    }
    sizes[i] = strlen(text);
    if (sizes[i] >= MAX_SIZE) {
        printf("✗ test file %s too large\n", name);
        exit(1);
    }
    memcpy(contents[i], text, sizes[i]);
}

const char *test_files_get(const char *name)
{
    for (int i = 0; i < count; ++i) {
        if (!strcmp(names[i], name)) {
            contents[i][sizes[i]] = '\0';
            return contents[i];
        }
    }
    return NULL;
}

FRESULT f_open(FIL *fp, const TCHAR *path, BYTE mode)
{
    if (mode & FA_CREATE_ALWAYS) {
        test_files_set(path, "");
    }
    for (int i = 0; i < count; ++i) {
        if (!strcmp(names[i], path)) {
            fp->index = i;
            fp->pos = 0;
            return FR_OK;
        }
    }
    return FR_NO_FILE;
}

FRESULT f_close(FIL *fp)
{
    (void)fp;
    return FR_OK;
}

TCHAR *f_gets(TCHAR *buff, int len, FIL *fp)
{
    int n = 0;
    while (n < len - 1 && fp->pos < sizes[fp->index]) {
        char c = contents[fp->index][fp->pos++];
        buff[n++] = c;
        if (c == '\n') break;
    }
    buff[n] = '\0';
    return n ? buff : NULL;
}

int f_puts(const TCHAR *str, FIL *fp)
{
    size_t len = strlen(str);
    if (sizes[fp->index] + len >= MAX_SIZE) {
        printf("✗ test file too large\n");
        exit(1);
    }
    memcpy(contents[fp->index] + sizes[fp->index], str, len);
    sizes[fp->index] += len;
    return (int)len;
}

int f_eof(FIL *fp)
{
    return fp->pos == sizes[fp->index];
}
