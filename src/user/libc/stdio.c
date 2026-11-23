#include "stdio.h"
#include "stdint.h"
#include "errno.h"
#include "stdlib.h"
#include "string.h"
#include "unistd.h"
#include "fcntl.h"
#include "sys/stat.h"

struct sodium_file { int fd; int error; int eof; };
static struct sodium_file standard_streams[3] = {{0,0,0},{1,0,0},{2,0,0}};
FILE *stdin = &standard_streams[0];
FILE *stdout = &standard_streams[1];
FILE *stderr = &standard_streams[2];

int fileno(FILE *stream) { return stream ? stream->fd : -1; }
int ferror(FILE *stream) { return stream ? stream->error : 1; }
int feof(FILE *stream) { return stream ? stream->eof : 0; }
int fputc(int character, FILE *stream) {
    unsigned char c = (unsigned char)character;
    if (!stream || write(stream->fd, &c, 1) != 1) {
        if (stream) stream->error = 1;
        return EOF;
    }
    return c;
}
int fputs(const char *text, FILE *stream) {
    if (!text || !stream) return EOF;
    size_t n = strlen(text);
    if (write(stream->fd, text, n) != (ssize_t)n) { stream->error = 1; return EOF; }
    return 0;
}
int puts(const char *text) {
    if (fputs(text, stdout) == EOF || fputc('\n', stdout) == EOF) return EOF;
    return 0;
}
size_t fwrite(const void *ptr, size_t size, size_t count, FILE *stream) {
    if (!stream || size == 0 || count == 0) return 0;
    if (!ptr || count > UINT32_MAX / size) return 0;
    size_t n = size * count;
    ssize_t written = write(stream->fd, ptr, n);
    if (written < 0) { stream->error = 1; return 0; }
    return (size_t)written / size;
}
size_t fread(void *ptr, size_t size, size_t count, FILE *stream) {
    if (!stream || size == 0 || count == 0) return 0;
    if (!ptr || count > UINT32_MAX / size) return 0;
    size_t n = size * count;
    ssize_t got = read(stream->fd, ptr, n);
    if (got < 0) { stream->error = 1; return 0; }
    if (got == 0) stream->eof = 1;
    return (size_t)got / size;
}
int fflush(FILE *stream) { (void)stream; return 0; }

static void fmt_char(char *buffer, size_t capacity, size_t *length, char ch) {
    if (*length + 1 < capacity) buffer[*length] = ch;
    ++*length;
}
static void fmt_unsigned(char *buffer, size_t capacity, size_t *length,
                         uint64_t value, unsigned base, int upper,
                         int width, int precision, int left, int zero, char sign) {
    char digits[65]; int n = 0;
    const char *alphabet = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do { digits[n++] = alphabet[value % base]; value /= base; } while (value && n < 64);
    while (n < precision && n < 64) digits[n++] = '0';
    int total = n + (sign != 0);
    int padding = width > total ? width - total : 0;
    char pad = zero && !left && precision < 0 ? '0' : ' ';
    if (!left && pad == ' ') while (padding--) fmt_char(buffer, capacity, length, ' ');
    if (sign) fmt_char(buffer, capacity, length, sign);
    if (!left && pad == '0') while (padding--) fmt_char(buffer, capacity, length, '0');
    while (n) fmt_char(buffer, capacity, length, digits[--n]);
    if (left) while (padding--) fmt_char(buffer, capacity, length, ' ');
}
static void fmt_double(char *out, double value, int decimals) {
    size_t n = 0;
    if (value < 0) { out[n++] = '-'; value = -value; }
    if (value > 9000000000000000.0) value = 9000000000000000.0;
    uint64_t scale = 1;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    uint64_t whole = (uint64_t)value;
    uint64_t fraction = (uint64_t)((value - (double)whole) * (double)scale + 0.5);
    if (fraction >= scale && scale) { ++whole; fraction = 0; }
    char digits[24]; int count = 0;
    do { digits[count++] = (char)('0' + whole % 10); whole /= 10; } while (whole && count < 22);
    while (count) out[n++] = digits[--count];
    if (decimals) {
        out[n++] = '.';
        for (int i = decimals - 1; i >= 0; --i) {
            uint64_t divisor = 1; for (int j = 0; j < i; ++j) divisor *= 10;
            out[n++] = (char)('0' + (fraction / divisor) % 10);
        }
    }
    out[n] = 0;
}
int vsnprintf(char *buffer, size_t capacity, const char *format, va_list args) {
    if (!format || (!buffer && capacity)) return -1;
    size_t length = 0;
    while (*format) {
        if (*format != '%') { fmt_char(buffer, capacity, &length, *format++); continue; }
        ++format;
        if (*format == '%') { fmt_char(buffer, capacity, &length, *format++); continue; }
        int left = 0, zero = 0, plus = 0, space = 0;
        for (;;) {
            if (*format == '-') left = 1;
            else if (*format == '0') zero = 1;
            else if (*format == '+') plus = 1;
            else if (*format == ' ') space = 1;
            else break;
            ++format;
        }
        int width = 0, precision = -1;
        if (*format == '*') { width = va_arg(args, int); ++format; if (width < 0) { left = 1; width = -width; } }
        else while (*format >= '0' && *format <= '9') { if (width < 10000) width = width * 10 + (*format - '0'); ++format; }
        if (*format == '.') {
            ++format; precision = 0;
            if (*format == '*') { precision = va_arg(args, int); ++format; if (precision < 0) precision = -1; }
            else while (*format >= '0' && *format <= '9') { if (precision < 10000) precision = precision * 10 + (*format - '0'); ++format; }
        }
        int length_mod = 0;
        if (*format == 'z') { length_mod = 3; ++format; }
        else if (*format == 'l') { ++format; length_mod = 1; if (*format == 'l') { ++format; length_mod = 2; } }
        else if (*format == 'h') { ++format; length_mod = -1; if (*format == 'h') { ++format; length_mod = -2; } }
        char conv = *format ? *format++ : 0;
        if (conv == 's') {
            const char *s = va_arg(args, const char *); if (!s) s = "(null)";
            size_t n = strlen(s); if (precision >= 0 && n > (size_t)precision) n = (size_t)precision;
            size_t pad = width > 0 && (size_t)width > n ? (size_t)width - n : 0;
            if (!left) while (pad--) fmt_char(buffer, capacity, &length, ' ');
            for (size_t i = 0; i < n; ++i) fmt_char(buffer, capacity, &length, s[i]);
            if (left) { pad = width > 0 && (size_t)width > n ? (size_t)width - n : 0; while (pad--) fmt_char(buffer, capacity, &length, ' '); }
        } else if (conv == 'c') {
            char c = (char)va_arg(args, int);
            if (!left && width > 1) for (int i = 1; i < width; ++i) fmt_char(buffer, capacity, &length, ' ');
            fmt_char(buffer, capacity, &length, c);
            if (left && width > 1) for (int i = 1; i < width; ++i) fmt_char(buffer, capacity, &length, ' ');
        } else if (conv == 'd' || conv == 'i') {
            int64_t signed_value = length_mod == 2 ? va_arg(args, long long) :
                (length_mod == 1 ? va_arg(args, long) : (length_mod == 3 ? (int64_t)va_arg(args, size_t) : va_arg(args, int)));
            uint64_t magnitude = signed_value < 0 ? (uint64_t)(-(signed_value + 1)) + 1 : (uint64_t)signed_value;
            fmt_unsigned(buffer, capacity, &length, magnitude, 10, 0, width, precision < 0 ? 1 : precision, left, zero,
                         signed_value < 0 ? '-' : (plus ? '+' : (space ? ' ' : 0)));
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o' || conv == 'p') {
            uint64_t value = conv == 'p' ? (uintptr_t)va_arg(args, void *) :
                (length_mod == 2 ? va_arg(args, unsigned long long) :
                 (length_mod == 1 ? va_arg(args, unsigned long) :
                  (length_mod == 3 ? va_arg(args, size_t) : va_arg(args, unsigned int))));
            fmt_unsigned(buffer, capacity, &length, value, conv == 'x' || conv == 'X' || conv == 'p' ? 16 : (conv == 'o' ? 8 : 10), conv == 'X', width, precision < 0 ? 1 : precision, left, zero, 0);
        } else if (conv == 'f' || conv == 'F') {
            double d = va_arg(args, double);
            char temp[96]; int decimals = precision < 0 ? 6 : (precision > 9 ? 9 : precision);
            fmt_double(temp, d, decimals);
            size_t n = strlen(temp); for (size_t i = 0; i < n; ++i) fmt_char(buffer, capacity, &length, temp[i]);
        } else if (conv) {
            fmt_char(buffer, capacity, &length, '%'); fmt_char(buffer, capacity, &length, conv);
        }
    }
    if (capacity) buffer[length < capacity ? length : capacity - 1] = 0;
    return length > 0x7fffffffU ? -1 : (int)length;
}
int vsprintf(char *buffer, const char *format, va_list args) { return vsnprintf(buffer, UINT32_MAX, format, args); }
int snprintf(char *buffer, size_t capacity, const char *format, ...) {
    va_list args; va_start(args, format); int result = vsnprintf(buffer, capacity, format, args); va_end(args); return result;
}
int sprintf(char *buffer, const char *format, ...) {
    va_list args; va_start(args, format); int result = vsnprintf(buffer, UINT32_MAX, format, args); va_end(args); return result;
}
static int vstream_printf(FILE *stream, const char *format, va_list args) {
    va_list copy; va_copy(copy, args);
    int n = vsnprintf(0, 0, format, copy);
    va_end(copy);
    if (n < 0) return -1;
    char local[256];
    char *buffer = (size_t)n < sizeof(local) ? local : malloc((size_t)n + 1);
    if (!buffer) return -1;
    va_copy(copy, args);
    int rendered = vsnprintf(buffer, (size_t)n + 1, format, copy);
    va_end(copy);
    size_t written = rendered < 0 ? 0 : fwrite(buffer, 1, (size_t)rendered, stream);
    if (buffer != local) free(buffer);
    return rendered == n && written == (size_t)n ? n : -1;
}
int vfprintf(FILE *stream, const char *format, va_list args) { return vstream_printf(stream, format, args); }
int vprintf(const char *format, va_list args) { return vstream_printf(stdout, format, args); }
int fprintf(FILE *stream, const char *format, ...) {
    va_list args; va_start(args, format); int n = vfprintf(stream, format, args); va_end(args); return n;
}
int printf(const char *format, ...) {
    va_list args; va_start(args, format); int n = vprintf(format, args); va_end(args); return n;
}
int perror(const char *message) { if (message && *message) { fputs(message, stderr); fputs(": ", stderr); } fputs("I/O error\n", stderr); return 0; }
int getc(FILE *stream) {
    unsigned char c;
    if (!stream) return EOF;
    ssize_t n = read(stream->fd, &c, 1);
    if (n != 1) { if (n == 0) stream->eof = 1; else stream->error = 1; return EOF; }
    return c;
}
int getchar(void) { return getc(stdin); }
char *fgets(char *buffer, int size, FILE *stream) {
    if (!buffer || size <= 0 || !stream) return 0;
    int i = 0;
    while (i + 1 < size) {
        int c = getc(stream);
        if (c == EOF) break;
        buffer[i++] = (char)c;
        if (c == '\n') break;
    }
    if (!i) return 0;
    buffer[i] = 0;
    return buffer;
}

/* Sodium currently has no process-visible regular-file descriptor API. */
FILE *fopen(const char *path, const char *mode) { (void)path; (void)mode; errno = EOPNOTSUPP; return 0; }
FILE *fdopen(int fd, const char *mode) { (void)fd; (void)mode; errno = EOPNOTSUPP; return 0; }
FILE *freopen(const char *path, const char *mode, FILE *stream) { (void)path; (void)mode; (void)stream; errno = EOPNOTSUPP; return 0; }
int open(const char *path, int flags, ...) { (void)path; (void)flags; errno = EOPNOTSUPP; return -1; }
int fclose(FILE *stream) {
    if (!stream || stream == stdin || stream == stdout || stream == stderr) { errno = EINVAL; return EOF; }
    int rc = close(stream->fd);
    free(stream);
    return rc;
}
int fseek(FILE *stream, long offset, int origin) { (void)stream; (void)offset; (void)origin; errno = EOPNOTSUPP; return -1; }
long ftell(FILE *stream) { (void)stream; errno = EOPNOTSUPP; return -1; }
int setvbuf(FILE *stream, char *buffer, int mode, size_t size) { (void)stream; (void)buffer; (void)mode; (void)size; return 0; }
int remove(const char *path) { (void)path; errno = EOPNOTSUPP; return -1; }
int rename(const char *old_path, const char *new_path) { (void)old_path; (void)new_path; errno = EOPNOTSUPP; return -1; }
int ftruncate(int fd, off_t length) { (void)fd; (void)length; errno = EOPNOTSUPP; return -1; }
off_t lseek(int fd, off_t offset, int whence) { (void)fd; (void)offset; (void)whence; errno = EOPNOTSUPP; return -1; }
int stat(const char *path, struct stat *buffer) { (void)path; (void)buffer; errno = EOPNOTSUPP; return -1; }
int fstat(int fd, struct stat *buffer) { (void)fd; (void)buffer; errno = EOPNOTSUPP; return -1; }
int mkdir(const char *path, mode_t mode) { (void)path; (void)mode; errno = EOPNOTSUPP; return -1; }
int unlink(const char *path) { (void)path; errno = EOPNOTSUPP; return -1; }
int isatty(int fd) { return fd >= 0 && fd <= 2; }
char *setlocale(int category, const char *locale) {
    static char c_locale[] = "C";
    (void)category; (void)locale;
    return c_locale;
}
