/* Mochi: stand-in for the closed libsystem_configuration, with the hooks that fork() calls. */
void _libSC_info_fork_prepare(void) { }
void _libSC_info_fork_parent(void) { }
void _libSC_info_fork_child(void) { }
