/* Mochi: stand-in for the closed libsystem_sanitizers. */
void
_sanitizers_init(const char *envp[], const char *apple[])
{
	(void)envp, (void)apple;
}
