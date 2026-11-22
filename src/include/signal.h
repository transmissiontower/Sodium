#ifndef SODIUM_SIGNAL_H
#define SODIUM_SIGNAL_H
typedef void (*sighandler_t)(int);
#define SIGINT 2
#define SIGPIPE 13
#define SIG_IGN ((sighandler_t)1)
#define SIG_DFL ((sighandler_t)0)
sighandler_t signal(int signal_number, sighandler_t handler);
#endif
