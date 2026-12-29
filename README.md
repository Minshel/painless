# painless

A lightweight, zero-dependency Linux shell written in C11.

## Features

- Interactive line editing (raw `termios`, zero external dependencies)
  - Cursor movement (Left/Right, Home/End, `Ctrl-A`/`Ctrl-E`)
  - Editing shortcuts (`Ctrl-K`, `Ctrl-U`, `Ctrl-W`, `Ctrl-L`, `Ctrl-C`, `Ctrl-D`)
  - Persistent command history (`~/.painless_history`, Up/Down arrows)
  - Tab completion for builtins, commands in `$PATH`, and file paths
- Tokenizing & expansion
  - Single quotes (`'...'`), double quotes (`"..."`), backslash escapes (`\x`)
  - Variable expansion (`$VAR`, `${VAR}`, `$?`, `$$`)
  - Tilde expansion (`~`, `~/...`)
  - Comments (`# ...`)
- Execution
  - Pipelines (`cmd1 | cmd2 | ...`)
  - Redirections (`<`, `>`, `>>`, `2>`, `2>>`)
  - Command lists & conditionals (`;`, `&&`, `||`)
  - Background jobs (`&`) with automatic zombie reaping
  - Script execution (`painless script.sh`) and one-liners (`painless -c "cmd"`)
  - Startup config (`~/.painlessrc`)
- Builtins
  - `cd [dir|-]`, `pwd`, `echo [-n]`, `export`, `unset`, `env`
  - `alias`, `unalias`, `type`, `history`, `source` / `.`, `clear`, `help`, `exit`
- Optional Colored Commands (`colorfuncs`)
  - Disabled by default; enable in `~/.painfile.ps` with `const var colorfuncs int = 1`
  - Syntax highlighting in `cat`, `head`, `tail`, and `nl` for 25+ languages (C, C++, PSL, Python, Rust, Go, JS/TS, Java/Kotlin/C#, Zig, Lua, Ruby, PHP, Shell, SQL, HTML/XML, CSS, JSON, YAML, TOML/INI, Markdown, Makefile, Diff, Dockerfile, Assembly, Perl, Swift, Haskell, Nix, Logs)
  - Colored output for `ls`, `dir`, `vdir`, `grep`, `egrep`, `fgrep`, `diff`, `ip`, `dmesg`, `tree`, `jq`, `ps`, `df`, `du`, `free`, `stat`, `id`, `uname`, `wc`, `find`, `ping`, `ss`, `netstat`, `mount`, `lsblk`, `findmnt`, `lscpu`, `printenv`, `uptime`, `w`, `who`, `date`, `cal`, and shell builtins (`pwd`, `env`, `export`, `alias`, `type`, `history`, `jobs`, `help`)

## Build

Requires `clang` and `bmake`.

On Void Linux:

```sh
sudo xbps-install -S clang bmake glibc-devel
```

Then build and run:

```sh
bmake
./painless
```

Optionally install to `/usr/local/bin/painless`:

```sh
sudo bmake install
```

## Usage

```sh
./painless                  # interactive mode (loads $USER_HOME/.painfile.ps)
./painless -c "ls -la"      # execute a single command string
./painless reread           # reload $USER_HOME/.painfile.ps
./psl script.ps             # run a Painless Script Language (PSL) file
./psl -sh script.ps         # convert a PSL script to POSIX sh
```

Inside `painless`, run `reread` to reload `$USER_HOME/.painfile.ps` (falls back to `$HOME/.painfile.ps`).
