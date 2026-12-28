.section .modules, "a"

.global _mod_storage_server_start
.global _mod_storage_server_end
_mod_storage_server_start:
.incbin "build_aarch64_user/storage_server.elf"
_mod_storage_server_end:

.global _mod_input_server_start
.global _mod_input_server_end
_mod_input_server_start:
.incbin "build_aarch64_user/input_server.elf"
_mod_input_server_end:

.global _mod_time_server_start
.global _mod_time_server_end
_mod_time_server_start:
.incbin "build_aarch64_user/time_server.elf"
_mod_time_server_end:

.global _mod_display_start
.global _mod_display_end
_mod_display_start:
.incbin "build_aarch64_user/display_server.elf"
_mod_display_end:

.global _mod_wm_start
.global _mod_wm_end
_mod_wm_start:
.incbin "build_aarch64_user/desktop_wm.elf"
_mod_wm_end:

.global _mod_shell_start
.global _mod_shell_end
_mod_shell_start:
.incbin "build_aarch64_user/session_shell.elf"
_mod_shell_end:

.global _mod_terminal_start
.global _mod_terminal_end
_mod_terminal_start:
.incbin "build_aarch64_user/terminal.elf"
_mod_terminal_end:

.global _mod_ttysh_start
.global _mod_ttysh_end
_mod_ttysh_start:
.incbin "build_aarch64_user/ttysh.elf"
_mod_ttysh_end:

.global _mod_init_start
.global _mod_init_end
_mod_init_start:
.incbin "build_aarch64_user/init.elf"
_mod_init_end:
