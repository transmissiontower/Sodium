sysdep_supported_options = {'posix': true}

libc_include_dirs += include_directories('include')
libc_sources += files('entry.cpp')
rtld_include_dirs += include_directories('include', meson.get_external_property('sodium_src'))
# Static libc.a already includes the entire runtime loader archive.
rtld_sources += files('sysdeps.cpp')

if not no_headers
    install_subdir('include/abi-bits', install_dir: get_option('includedir'), follow_symlinks: true)
endif
