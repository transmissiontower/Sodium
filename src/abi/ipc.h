#ifndef IPC_H
#define IPC_H
#include "stdint.h"
#define IPC_ERR_QUEUE_FULL (-2)
typedef struct {
    int sender_pid;
    int type;
    uint32_t data1, data2, data3;
    uint8_t payload[4096];
} message_t;
#define MSG_OK 100
#define MSG_ERROR 101
#define MSG_WIN_CREATE 50
#define MSG_WIN_PRINT 51
#define MSG_WIN_CLEAR 52
#define MSG_WIN_CREATED 53
#define MSG_WIN_CLOSE 54
#define WIN_CLIENT_HEADER 1u
#define WIN_PLACE_LEFT 2u
#define WIN_PLACE_RIGHT 4u
#define MSG_KEY_EVENT 200
#define MSG_MOUSE_EVENT 201
#define MSG_FILE_OPEN 300
#define MSG_FILE_SIZE 301
#define MSG_REQ_DATA 302
#define MSG_FILE_DATA 303
#define MSG_FILE_SAVE 304
#define MSG_DIR_REQ 305
#define MSG_DIR_REPLY 306
// Buffer sizes include the terminating NUL. The ext2 name field is one byte.
#define QK_NAME_SIZE 256
#define QK_PATH_SIZE 1024
#define DIR_CASE_SENSITIVE 1u // MSG_DIR_REPLY data3
#define MSG_DIR_CREATE 307
#define MSG_FILE_SAVE_BEGIN 308
#define MSG_FILE_SAVE_CHUNK 309
#define MSG_FILE_SAVE_END 310
#define MSG_FILE_READ 311
#define MSG_FILE_PEEK 312
#define MSG_FILE_TOUCH 313
#define MSG_WIN_SET_PIXEL 55
#define MSG_WIN_DRAW_LINE 56
#define MSG_WIN_DRAW_RECT 57
#define MSG_WIN_DRAW_RECT_ROUNDED 58
#define MSG_WIN_PRINT_AT 59
#define MSG_WIN_COLOR 60
#define MSG_PROCESS_TERMINATED 61
#define MSG_WIN_BLIT_PIXELS 62
#define MSG_WIN_MAP_BUFFER 63
#define MSG_WIN_BUFFER_INFO 64
#define MSG_WIN_DIRTY 65
#define MSG_WIN_RESIZED 66
#define MSG_WIN_RESIZE  67
#define MSG_WIN_DRAW_ICON 68
#define MSG_WIN_SET_CAPTION 69
#define MSG_COMPOSITOR_SUSPEND 70
#define MSG_COMPOSITOR_RESUME 71
#define MSG_INPUT_REDIRECT 72
#define MSG_INPUT_RESTORE 73
#define MSG_INPUT_INJECT 74
#define MSG_WM_DRAG_BEGIN 75
#define MSG_WM_DRAG_UPDATE 76
#define MSG_WM_MOVE 77
#define MSG_WM_RESIZE 78
#define MSG_DESKTOP_GET_STATE 79
#define MSG_DESKTOP_STATE 80
#define MSG_DESKTOP_SWITCH_WORKSPACE 81
#define MSG_DESKTOP_FOCUS_WINDOW 82
#define MSG_DESKTOP_PANEL_UPDATE 83
#define MSG_WM_RESIZE_BEGIN 84
#define DESKTOP_PANEL_HEIGHT 46
#define DESKTOP_WORKSPACES 4
#define DESKTOP_WINDOW_LIMIT 4
#define DESKTOP_PANEL_HIT_LIMIT 16
typedef struct {
    uint32_t start, end;
} desktop_panel_hit_t;
typedef struct {
    uint32_t id;
    uint32_t owner_pid;
    uint32_t workspace;
    char title[48];
} desktop_window_info_t;
#define MSG_ALARM 500
#define MSG_SIGNAL 501
#define MSG_TERM_ATTACH 600
// Payload contains arguments, NUL, cwd, NUL, then a quoted-byte bitmap.
// data3 points at cwd, or is zero for legacy senders.
#define MSG_CLI_START 601
#define MSG_TTY_OUTPUT 603
#define MSG_PICKER_OPEN 700
#define MSG_PICKER_RESULT 701
#define MSG_CLIP_SET 710
#define MSG_CLIP_GET 711
#define MSG_CLIP_DATA 712
#define MSG_FILE_MOVE 330
#define MSG_FILE_DELETE 331
#define MSG_DIR_REMOVE 332
#define MSG_FILE_LINK 333
#define MSG_FILE_SYMLINK 334
#define MSG_FILE_READLINK 335
#define MSG_FILE_RENAME 336
#define MSG_FILE_UNLINK 337
#define MSG_DISK_LIST 320
#define MSG_DISK_LIST_REPLY 321
#define MSG_DISK_EJECT 322
#define MSG_DISK_MOUNT 323
#define MSG_DISK_STATUS 324
#define MSG_DISK_CHANGED 325
#define MSG_DISK_SUBSCRIBE 326
#define MSG_DRAG_START  800
#define MSG_DRAG_OVER   801
#define MSG_DRAG_LEFT   802
#define MSG_DROP        803
#define MSG_DRAG_CANCEL 804
#define MSG_FILEMGR_NAVIGATE 810
#endif
