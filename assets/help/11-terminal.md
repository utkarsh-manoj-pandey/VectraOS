<!-- Programming | terminal | The terminal | command line shell bash vsh commands sudo script cd ls grep -->
# The terminal

[Terminal](run:terminal) opens a command line. Tab completes names, the arrow keys bring back what you typed before, and Ctrl + R searches in it.

## The commands you need most

| Command | What it does |
|---|---|
| `ls`, `ls -la` | What is in this folder |
| `cd Documents`, `cd ..` | Go into a folder, go up |
| `cp a b`, `mv a b`, `rm a` | Copy, move or rename, delete (without a trash) |
| `mkdir new` | Make a folder |
| `cat file`, `less file` | Show a file, page by page |
| `edit file` | Change a file |
| `grep word *.txt` | Find a word in files |
| `find . -name '*.jpg'` | Find files by name |
| `ps`, `top`, `kill 123` | Running programs, and ending one |
| `df`, `du -sh *` | Space on the drives, size of folders |
| `ip`, `ping 1.1.1.1`, `wget URL` | Network |
| `vfetch` | The system at a glance |
| `open file` | Open a file with its app |
| `help`, `ls --help` | All commands, help for one |

## Doing something as the administrator

Put `sudo` before a command. It asks for your password. The system itself, under `/system`, cannot be changed even then: it is read only.

## Shell

The shell of VectraOS is called `vsh`. It understands the usual shell language: variables, pipes, loops, functions, arrays. `bash` is there as well when the full languages are installed. Your own settings go into `~/.vshrc`.
