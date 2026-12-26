# Mini Shell

A small Unix shell written in C++. It reads a command line, splits it into tokens, builds a command table, and runs it with `fork`, `execvp`, `pipe` and `dup2`.

Lab 3 for **CC373: Operating Systems**, Computer and Communication Engineering, Faculty of Engineering, Alexandria University. Built on the starter template provided with the course.

## Features

| Feature | Example |
| --- | --- |
| Run programs with arguments | `ls -la` |
| Pipes of any length | `ls \| sort \| head -3` |
| Redirect output (overwrite, append) | `echo hi > out.txt`, `echo hi >> out.txt` |
| Redirect input | `sort < names.txt` |
| Redirect errors | `ls missing 2> err.txt` |
| Append output and errors to one file | `ls missing . >>& all.txt` |
| Background commands | `sleep 10 &` |
| Wildcards `*` and `?` | `echo *.cc` |
| Double quotes | `echo "a   b"`, `cat "my file.txt"` |
| Built-in commands | `cd`, `exit` |
| `Ctrl+C` stops the running command, not the shell | |
| Log of finished child processes | `shell.log` |

## Build and run

You need Linux, `g++` and `make`. On Ubuntu:

```bash
sudo apt update
sudo apt install g++ make
```

Then:

```bash
make
./myshell
```

Type `exit` or press `Ctrl+D` to leave. `make clean` removes the build files.

### Example session

```text
myshell>echo "hello   world" > greeting.txt
myshell>cat greeting.txt
hello   world
myshell>ls *.cc | wc -l
2
myshell>cd /tmp
myshell>pwd
/tmp
myshell>exit
Good bye!!
```

## Project structure

| File | Purpose |
| --- | --- |
| `tokenizer.h`, `tokenizer.cc` | Split the input line into typed tokens |
| `command.h` | `SimpleCommand` and `Command` structures (the command table) |
| `command.cc` | Prompt, parser, execution, signal handling and logging |
| `Makefile` | Builds `myshell` |

## How it works

1. **Tokenize:** the line is split on spaces, except inside double quotes. Each token is a word or an operator.
2. **Parse:** tokens fill the command table: one row per command in the pipeline, plus the redirection files and the background flag. Syntax errors are reported here and nothing runs.
3. **Execute:** the shell creates the pipes and forks one child per command. Each child connects its input and output, then calls `execvp`. `cd` and `exit` run in the shell itself, because a child cannot change its parent's directory or end it.
4. **Wait:** the shell waits for foreground commands. A `SIGCHLD` handler collects background ones, so they do not stay as zombies.

Each finished child adds a line to `shell.log`, in the directory where the shell was started:

```text
Child process 10077 terminated
```

## Limitations

- Operators need spaces around them: `echo hi > file`, not `echo hi>file`.
- In a pipeline, `<` applies to the first command, and `>`, `>>`, `2>` and `>>&` apply to the last one.
- There are no variables (`$HOME`), `~`, single quotes or backslash escapes.
- There is no job control, so `Ctrl+C` also stops background commands.

## License

Released under the BSD 3-Clause License. See [LICENSE](LICENSE).
