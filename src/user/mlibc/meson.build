sysdep_supported_options = {'posix': true}

libc_include_dirs += include_directories('include')
rtld_include_dirs += include_directories('include')

if not no_headers
    install_subdir('include/abi-bits', install_dir: get_option('includedir'), follow_symlinks: true)
endif
