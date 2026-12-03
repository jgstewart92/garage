/* Buffer-in/buffer-out entry for the GPS-logger reader (vbo2dlog.c, unchanged).
 * The reader opens files by path; here fopen and stderr are redirected to memory so the same C runs as WebAssembly. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *in_name;
static char *in_buf, *out_buf, *err_buf;
static size_t in_len, out_len, err_len;
static FILE *err_file;

static FILE *memory_fopen(const char *path, const char *mode)
{
    if (in_name && !strcmp(path, in_name) && mode[0] == 'r')
        return fmemopen(in_buf, in_len, "rb");
    if (mode[0] == 'w')
        return open_memstream(&out_buf, &out_len);
    return NULL;
}

#define fopen memory_fopen
#undef stderr
#define stderr err_file
#define V2D_NO_MAIN
#include "vbo2dlog.c"
#undef fopen

__attribute__((export_name("logger_alloc"))) char *logger_alloc(size_t n) { return malloc(n ? n : 1); }

/* name: file name (NUL-terminated, no '/'), data/len: the logger file. 0 = dlog in logger_out, 1 = refused (logger_err). */
__attribute__((export_name("logger_convert"))) int logger_convert(const char *name, char *data, size_t len)
{
    free(out_buf);
    free(err_buf);
    out_buf = err_buf = NULL;
    out_len = err_len = 0;
    in_name = name;
    in_buf = data;
    in_len = len;
    err_file = open_memstream(&err_buf, &err_len);
    if (!err_file)
        return 1;
    int rc = run(name, "out.dlog.csv");
    fclose(err_file);
    err_file = NULL;
    in_name = NULL;
    return rc;
}
__attribute__((export_name("logger_out"))) const char *logger_out(void) { return out_buf; }
__attribute__((export_name("logger_out_len"))) size_t logger_out_len(void) { return out_len; }
__attribute__((export_name("logger_err"))) const char *logger_err(void) { return err_buf; }
__attribute__((export_name("logger_err_len"))) size_t logger_err_len(void) { return err_len; }
__attribute__((export_name("logger_free"))) void logger_free(void *p) { free(p); }
