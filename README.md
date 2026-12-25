# dckit

Shared settings, color themes and key conventions for the dc programs. One C
header, nothing but libc. Only its [tests](#tests) need more. Here is also
[dcinst](#dcinst-gets-builds-and-installs), which installs the programs.

**No program needs this repository.** Each has its own copy of `dckit.h`, so it
builds and runs alone, and the shared settings are optional too.

## Shared settings

```sh
mkdir -p ~/.config/dc && cp config.example ~/.config/dc/config
```

From then on the programs have the same theme, and `t` in one of them changes it
for all. The others follow at their next start. Without the file every program
keeps to its own settings and saves its theme in its own file.

What goes first: the command line, the program's own configuration, the shared
settings, the default of the program. To give one program a theme of its own,
write `theme = NAME` in its own file; `t` then changes only that.

### Which program has which theme

```sh
./themes.sh
```

```
PROGRAM    THEME          SET      FILE
dcmon      gruvbox        shared   ~/.config/dc/config
dcnotes    nord           own      ~/.config/dcnotes/config
...
Shared theme: gruvbox
With a theme of their own: dcnotes
```

| Set | Meaning |
|---|---|
| `own` | the program has its own theme, so `t` in the others does not change it; take the `theme` line out of the file to follow the shared one |
| `shared` | from the shared settings |
| `last` | only dcamp: the theme it had last, used when nothing is shared |
| `-` | nothing is set, so the look the program was made with |

It only reads files, and needs nothing but a shell and awk. dcsaver has its own
theme in `--palette` of the variable `DCSAVER_OPTS`. What is given on the command
line of a program is not seen.

Mistakes in the shared file are passed over without a message, because it may be
newer than a program that reads it.

## Your own themes

`~/.config/dc/themes/NAME.theme` with any of these. What is left out is as in
`midnight`.

```ini
background = #101418
panel = #181e24
line = #2c3640
faint = #4c5a68
dim = #8090a0
text = #d0d8e0
bright = #ffffff
accent = #60c0f0
accent2 = #c090f0
selection_bg = #284058
selection_fg = #ffffff
cool = #4080c0
good = #70d080
warn = #f0c060
bad = #f06070
series1 = #60c0f0
```

`series1` to `series8` are for charts: cyan, green, blue, purple, yellow, orange,
deep blue and teal in most themes. The name can have letters, digits, `-` and `_`,
and must not be that of a built-in theme.

## Keys

| Key | Action |
|---|---|
| `?`, `F1` | help |
| `q`, `Ctrl-C` | quit |
| `Esc` | one step back |
| `/` | search or filter |
| `t` | choose a theme: arrows, `j` `k` or `t` `T` show the next one, `Enter` keeps it, `Esc` cancels |
| arrows, `j` `k`, `PgUp` `PgDn`, `Home` `End` | move |
| `Space` | pause, where something is live |
| `r` | refresh, where there is something to refresh |

A key that a program cannot use this way is free for something else. In editors
letters are text, so they use `Ctrl` keys, menus and `F1`; in dcnotes the theme is in
`Ctrl-P`.

## Is everything up to date?

```sh
./updates.sh
```

```
PROGRAM    VERSION   STATE
dcmon      1.2.0     up to date
dcrss      1.4.0     origin: 3 newer there
dcedit     1.3.0     origin: 1 only here

Not here: dcjson
Need a look: dcrss
```

Compares the `main` of each server with the programs in the directories beside this
one. The numbers are commits, because a program may change without a new version
number. It fetches what is new but leaves your files and branches alone: to update,
run `git pull` and `make install` in the directory of the program.

It does not know whether an **installed** program was built from the newest code. It
ends with 1 if something needs a look, and never asks for a password: a server that
wants one is shown as `cannot be asked`.

## dcinst gets, builds and installs

```sh
make
./dcinst
```

A list of the programs that are on [GitHub](https://github.com/SkrDotMe), in the
terminal. Choose the ones you want with `Space`, and press `g` to get and build them
or `i` to install them as well.

```
  d Directory   ~/src
  p Install to  /usr/local/bin  needs root rights
  s Get from    https://github.com/SkrDotMe

      PROGRAM   VERSION  UPDATED     NEWEST   INSTALLED  ON          STATE
 [ ]  dcjson    1.0.0    2026-12-23  1.0.0    1.0.0      2026-12-25  up to date
      JSON viewer that opens large files at once: tree, search, copy
 [✓]  dcmon     1.1.0    2026-11-30  1.2.0    1.1.0      2026-12-01  update: 4 commits
      System monitor: processor, memory, GPU, network and disks
```

`UPDATED` is the date of the last change in the source you have, and `ON` the day the
program was installed.

| Key | Action |
|---|---|
| `Space`, `a` | select a program, all or none |
| `u` | select those that have something newer |
| `g` | get the newest and build it |
| `i` | the same, and install it |
| `x` | stop the work |
| `r` | ask the servers again |
| `l` | log of what was done |
| `d`, `p`, `s` | change the directory, the install target or the server |

- **Needs** git, make and a C compiler: `sudo apt install git build-essential` or
  `sudo dnf install git gcc make`. dcfolio needs also `libssl-dev` or `openssl-devel`.
- **Directory:** each program is cloned to a directory of its own in it. Clones that
  are there already are used. At first it is the one that dckit is in, or `~/src`.
- **Root rights:** do not start dcinst with sudo. Getting and building are done as
  you. If the target needs root rights, as `/usr/local` does, dcinst asks first:

  | Answer | |
  |---|---|
  | `y` | only `make install` is run with sudo, and sudo asks for the password |
  | `h` | install to `~/.local/bin` or `~/bin` instead, from now on; offered if you have one of them |
  | `n`, `Esc` | leave the programs built but not installed |

  `~/bin` gets only the programs, without their manual pages. The directory must be in
  `PATH`; the question tells if it is not. `p` changes the target back.
- **Your own changes are safe:** a clone only goes forward on `main`. If it is on
  another branch, or has commits that do not go with the new ones, it is left as it is
  and the reason is in the log.
- Settings are in `~/.config/dcinst/config`: `directory`, `prefix` (the install
  target without `/bin`), `server`, `theme`.
- `./dcinst --list` prints the table without asking the servers. `--help` tells the
  other options.
- To remove a program, run `sudo make uninstall` in its directory. dcdocker and dcwar
  do not have that: remove the file from `/usr/local/bin`.

## Use in a program

```c
#define DCKIT_IMPLEMENTATION /* in one source file */
#include "dckit.h"
```

`dckit.h` tells about the functions. After a change here run `make test` and
`./sync.sh`, which updates the copies in the directories beside this one.
`./sync.sh --check` only tells which ones differ.

### Tests

`make test` needs a C compiler, make **and the libraries of AddressSanitizer and
UndefinedBehaviorSanitizer**, which look for memory errors. Without them the linker
says `cannot find libasan.so`. The programs themselves do not need them.
git is needed too, and tmux for the keys of dcinst; without tmux they are not tried.
`make -j4 test` runs the parts side by side.

| System | Install |
|---|---|
| Fedora, RHEL, Rocky, Alma | `sudo dnf install gcc make libasan libubsan` |
| Debian, Ubuntu | `sudo apt install build-essential`, which has them |

To run the tests without them, and without the search for memory errors:

```sh
make test CFLAGS="-O1 -g"
```
