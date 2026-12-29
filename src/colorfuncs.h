#ifndef COLORFUNCS_H
#define COLORFUNCS_H

#include <stdbool.h>
#include <stddef.h>

/* Returns true when `const var colorfuncs int = 1` is active and stdout can use color. */
bool colorfuncs_active(void);

/*
 * Attempt to execute a standard external command with colored output.
 * Intended to be called in the forked child process after redirections and
 * alias resolution.
 *
 * If the command is handled:
 *   - Either replaces the process via execvp() (does not return), or
 *   - Executes the built-in/filtered colorizer and sets *out_status, returning true.
 * If the command is not handled (or bypassed by flags), returns false so the
 * caller can fall back to normal execvp().
 */
bool colorfuncs_try_exec(char *const *argv, size_t argc, int *out_status);

#endif /* COLORFUNCS_H */
