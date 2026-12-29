#define STRINGIFY_PATH(path) #path
#define EXPAND_PATH(path) STRINGIFY_PATH(path)
#define MODULE_PATH(path) EXPAND_PATH(USER_DIR/path)

.section .modules, "a"

.global _mod_storage_server_start
.global _mod_storage_server_end
_mod_storage_server_start:
.incbin MODULE_PATH(servers/storage/storage_server.elf)
_mod_storage_server_end:

.global _mod_input_server_start
.global _mod_input_server_end
_mod_input_server_start:
.incbin MODULE_PATH(servers/input/input_server.elf)
_mod_input_server_end:

.global _mod_time_server_start
.global _mod_time_server_end
_mod_time_server_start:
.incbin MODULE_PATH(servers/time/time_server.elf)
_mod_time_server_end:

.global _mod_display_start
.global _mod_display_end
_mod_display_start:
.incbin MODULE_PATH(servers/display/display_server.elf)
_mod_display_end:

.global _mod_wm_start
.global _mod_wm_end
_mod_wm_start:
.incbin MODULE_PATH(desktop/window_manager.elf)
_mod_wm_end:

.global _mod_shell_start
.global _mod_shell_end
_mod_shell_start:
.incbin MODULE_PATH(desktop/shell.elf)
_mod_shell_end:

.global _mod_terminal_start
.global _mod_terminal_end
_mod_terminal_start:
.incbin MODULE_PATH(apps/terminal.elf)
_mod_terminal_end:

.global _mod_ttysh_start
.global _mod_ttysh_end
_mod_ttysh_start:
.incbin MODULE_PATH(apps/ttysh.elf)
_mod_ttysh_end:

.global _mod_init_start
.global _mod_init_end
_mod_init_start:
.incbin MODULE_PATH(init/init.elf)
_mod_init_end:
