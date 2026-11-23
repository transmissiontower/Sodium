#ifndef SODIUM_LOCALE_H
#define SODIUM_LOCALE_H
#define LC_ALL 0
#define LC_NUMERIC 1
char *setlocale(int category, const char *locale);
#endif
