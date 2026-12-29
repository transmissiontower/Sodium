#include "user/runtime/libapi.h"
#include <string.h>

typedef struct {
    uint32_t token;
    int32_t offset_x;
    int32_t offset_y;
    int request_type;
} Drag;

int main(void) {
    int display_pid = qk_get_server_pid(QK_SERVER_DISPLAY);
    if (display_pid < 0)
        return 1;

    Drag drag = {0};
    for (;;) {
        message_t message;
        if (qk_ipc_recv(&message) != 0 || message.sender_pid != display_pid)
            continue;

        Event event;
        if (message.type == MSG_WM_DRAG_BEGIN || message.type == MSG_WM_RESIZE_BEGIN) {
            memcpy(&event, message.payload, sizeof(event));
            drag = (Drag){message.data1, event.x - (int32_t)message.data2,
                          event.y - (int32_t)message.data3,
                          message.type == MSG_WM_RESIZE_BEGIN ? MSG_WM_RESIZE : MSG_WM_MOVE};
        } else if (message.type == MSG_WM_DRAG_UPDATE && drag.token &&
                   message.data1 == drag.token) {
            memcpy(&event, message.payload, sizeof(event));
            message_t change = {.type = drag.request_type, .data1 = drag.token,
                                .data2 = (uint32_t)(event.x - drag.offset_x),
                                .data3 = (uint32_t)(event.y - drag.offset_y)};
            if (event.type == EVENT_MOUSE_UP) {
                change.payload[0] = 1;
                drag.token = 0;
            }
            message.type = MSG_OK;
            qk_ipc_send_recv_type(display_pid, &change, &message);
        }
    }
}
