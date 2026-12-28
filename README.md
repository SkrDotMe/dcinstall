# dcinstall

Gets, builds, installs, updates and removes the dc programs, in the terminal. Here is also `dckit.h`: the
settings, color themes and key conventions that the programs share. Both are plain C
with nothing but libc. Only the [tests](#tests) need more.

**No program needs this repository.** Each has its own copy of `dckit.h`, so it
builds and runs alone, and the shared settings are optional too.

## Installing programs

```sh
make
./dcinstall
```

A list of the programs that are on [GitHub](https://github.com/SkrDotMe), in the
terminal. Choose the ones you want with `Space`, and press `g` to get and build them
or `i` to install them as well.

![The programs with their versions, dates and state; three with an update are selected](screenshots/list.png)

`UPDATED` is the date of the last change in the source you have, and `ON` the day the
program was installed.

Below the list are the source, the installed program and what the program keeps, with
their sizes. The source has also what was built and the history of git. `Keeps` tells
of the program's own directories in `~/.local/share`, `~/.cache`, `~/.local/state` and
`~/.config`; a vault of dcnotes in another place is not counted.

| Key | Action |
|---|---|
| `Space`, `a` | select a program, all or none |
| `u` | select those that have something newer |
| `Enter` | what an update changes, or how to use a script |
| `g` | get the newest and build it |
| `i` | the same, and install it |
| `Del`, `D` | remove an installed program |
| `x` | stop the work |
| `r` | ask the servers again |
| `l` | log of what was done |
| `d`, `p`, `s` | change the directory, the install target or the server |
| `U` | update dcinstall itself |

`Enter` shows the commits that an update would bring, or the latest ones if there is
nothing newer:

![Newer commits of dcfolio with their dates](screenshots/changes.png)

While it works, the log is below the list:

![Three programs being updated: one is built, two wait, and the log shows the commands](screenshots/build.png)

- **Needs** git, make and a C compiler: `sudo apt install git build-essential` or
  `sudo dnf install git gcc make`. dcfolio and dcrss need also `libssl-dev` or
  `openssl-devel`, and dcwar runs with curl. If something is missing, dcinstall tells
  the command that installs it before it builds anything.
- **Directory:** each program is cloned to a directory of its own in it. Clones that
  are there already are used. At first it is the one that dcinstall is in, or `~/src`.
- **Root rights:** do not start dcinstall with sudo. Getting and building are done as
  you. If the target needs root rights, as `/usr/local` does, dcinstall asks first:

  | Answer | |
  |---|---|
  | `y` | only `make install` is run with sudo, and sudo asks for the password |
  | `h` | install to `~/.local/bin` or `~/bin` instead, from now on; offered if you have one of them |
  | `n`, `Esc` | leave the programs built but not installed |

  ![The question before installing to /usr/local/bin, gruvbox theme](screenshots/ask.png)

  `~/bin` gets only the programs, without their manual pages. The directory must be in
  `PATH`; the question tells if it is not. `p` changes the target back.
- **Your own changes are safe:** a clone only goes forward on `main`. If it is on
  another branch, or has commits that do not go with the new ones, it is left as it is
  and the reason is in the log.
- Settings are in `~/.config/dcinstall/config`: `directory`, `prefix` (the install
  target without `/bin`), `server`, `theme`.
- `--help` tells the options.
- **Removing** asks first, and takes away the program with its manual page and
  completions. The source and your settings stay. If the source is not here, only the
  file in `bin` is removed.
- **dcinstall itself:** if its own clone is in the directory and has something newer on
  its server, the top line tells, and `U` gets and builds it. It is installed too if it
  was. Then start it again.

### Scripts

Below the programs are the scripts, under a heading of their own. They are inside
dcinstall, so they need no source or server: `i` installs one, `Del` removes it, and
`Enter` shows how to use it. A new version of a script comes with a new dcinstall;
update that first, and then the script is among those that `u` selects.

**dcsync** keeps the data of dcboard, dcfolio, dcnotes and dcrss the same on all your
machines. It fetches the data from your own server, runs the program here, and saves
the changes to the server when the program ends. Nothing runs on the server: the data
goes over SSH to a folder there, with git.

On every machine, beginning with the one that has the right data:

```sh
dcinstall --install dcsync
ssh-copy-id SERVER           # so that no password is asked
dcsync --setup SERVER        # makes the folder dcsync on the server
dcsync --sync                # sends the data, or gets it
dcsync --dcos                # dcos starts these programs through dcsync from now on
```

Without dcos, start a program with `dcsync dcnotes`.

- The machine and the server need git, and dcrss needs python3 to combine what you have
  read on two machines.
- Without a connection the programs work as usual, and the changes are saved the next time.
- If two machines have changed the same program, the changes are combined. Of the same
  note both versions stay.
- Data moves only when a program starts and ends. If you leave dcos running detached,
  `dcsync --sync` saves what has changed.
- If a machine has data of its own when it joins, that is moved to
  `~/.local/share/dcsync`, and the data of the server is taken.
- The server keeps old versions, also of what you remove, and the files are not
  encrypted there.

`dcsync --help` tells the rest.

### Without the screen

```sh
./dcinstall --install dcmon dcedit   # get, build and install these; "all" is all of them
./dcinstall --update                 # update those that are here
```

A new computer is ready with one command, here without root rights:

```sh
./dcinstall --prefix ~/.local --install all
```

`--update` tells what it did:

```
dcedit    up to date
dcfolio   2.1.0 to 2.1.3, 6 commits, installed
dcjson    left as it is: has changes of your own
dctop     1.0.0, 3 commits, built, not installed
```

- `--update` gets and builds what has something newer, and installs those that were
  installed. New programs are not added. dcinstall itself is updated as well.
- Nothing is asked but the password of sudo, and that only if something is to be
  installed to a place that needs root rights. The programs are listed right before it:
  `Installing to /usr/local/bin needs root rights: dcfolio, dctop`. For another
  computer: `ssh -t HOST dcinstall --update`.
- A program that is not on `main`, or has changes or commits of your own, is left alone.
- The log of a program is shown only if it fails. It ends with 1 if something could not
  be done.

### Versions and themes

```sh
./dcinstall --list           # what is here; does not ask the servers
./dcinstall --check          # asks every server of every program, too
./dcinstall --check --json   # the same as JSON
```

```
PROGRAM   VERSION  UPDATED     NEWEST   INSTALLED  ON          THEME              STATE
dcmon     1.2.0    2026-12-23  1.2.0    1.2.0      2026-12-25  gruvbox            up to date
dcnotes   0.1.0    2026-12-23  0.1.0    0.1.0      2026-12-25  nord own           origin: 1 only here
dcrss     1.4.0    2026-12-20  1.4.1    1.4.0      2026-12-21  gruvbox            origin: 3 newer there

Shared theme: gruvbox
With a theme of their own: dcnotes
Need a look: dcrss
```

- `--check` ends with 1 if something needs a look: something newer on a server, no
  answer, or a `dckit.h` that differs from the one here. It fetches what is new but
  leaves your files and branches alone, and never asks for a password.
- The numbers in `STATE` are commits, because a program may change without a new
  version number.
- `THEME` is what the program starts with. `own` is set for that program only, so `t`
  in the others does not change it; `last` is the theme dcamp had last, used when
  nothing is shared; `unknown` means that there is no such theme. dcsaver has its own
  in `--palette` of the variable `DCSAVER_OPTS`. In dcinstall itself the details of a
  program tell also the file.
- dcinstall is in these lists if it is here, but not on its own screen: it updates
  itself with `U`.

dcinstall runs on Linux and in WSL. A server at `localhost` of Windows may not answer from
WSL, and is then shown as `cannot be asked`.

## Shared settings

The dc programs can have one theme in common. The first choice behind `t` is
`shared`, which follows it, and it is what a program does if nothing else has been
chosen:

| In the choice of themes | |
|---|---|
| `shared` and `Enter` | follow the shared theme |
| a theme and `Enter` | only for this program |
| a theme and `s` | the shared theme, for all that follow it |

Those that are running change at once, and dcsaver at its next start. If there is no shared theme, `shared` is the
default of each program. The choice is `Ctrl-S` instead of `s` in dcnotes, where
letters search the list. dcsaver has no menu; `--palette shared` is its default.

`default` is the original look of each program. `shared (default)` means that nothing
else is shared at the moment. To have the original looks again after sharing another
theme, choose `default` in one of the programs and press `s`.

`s` writes the theme to `~/.config/dc/config`. The file can have other settings too:

```sh
mkdir -p ~/.config/dc && cp config.example ~/.config/dc/config
```

What goes first: the command line, the program's own configuration, the shared
settings, the default of the program. `theme = shared` in the own configuration is
the same as no theme there.

[`dcinstall --list`](#versions-and-themes) tells which program has which theme.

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
| `t` | choose a theme: arrows, `j` `k` or `t` `T` show the next one, `Enter` keeps it for this program, `s` for all, `Esc` cancels |
| arrows, `j` `k`, `PgUp` `PgDn`, `Home` `End` | move |
| `Space` | pause, where something is live |
| `r` | refresh, where there is something to refresh |

A key that a program cannot use this way is free for something else. In editors
letters are text, so they use `Ctrl` keys, menus and `F1`; in dcnotes the theme is in
`Ctrl-P`.

## dckit.h in a program

```c
#define DCKIT_IMPLEMENTATION /* in one source file */
#include "dckit.h"
```

`dckit.h` tells about the functions. After a change here run `make test` and
`./dcinstall --sync`, which updates the copies in the programs beside this one. Then build,
test and commit each of them. `./dcinstall --list` tells which copies differ. A new program
must be added to the list at the beginning of `dcinstall.c`.

### Tests

`make test` needs a C compiler, make **and the libraries of AddressSanitizer and
UndefinedBehaviorSanitizer**, which look for memory errors. Without them the linker
says `cannot find libasan.so`. The programs themselves do not need them.
git is needed too, and tmux for the keys of dcinstall; without tmux they are not tried.
`make -j4 test` runs the parts side by side.

| System | Install |
|---|---|
| Fedora, RHEL, Rocky, Alma | `sudo dnf install gcc make libasan libubsan` |
| Debian, Ubuntu | `sudo apt install build-essential`, which has them |

To run the tests without them, and without the search for memory errors:

```sh
make test CFLAGS="-O1 -g"
```

## License

MIT, see [LICENSE](LICENSE).
