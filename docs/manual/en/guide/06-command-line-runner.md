# Command-Line Runner

`rubraspice-cli` drives one VM over SPICE with no window: it connects, presses keys, types text, moves and clicks the mouse, waits for the screen, and saves screenshots of a region. It prints one JSON line per command, so a shell loop, a test suite or an AI agent can read what happened. Run one process per VM to drive many VMs.

It needs only what a viewer needs: the SPICE port and its password. It needs no host admin rights, `virsh` or QMP.

**Status:** the Linux build is a separate download on the release page, `rubraspice-cli-<version>-linux-x86_64`, a bare executable not inside an installer or an archive (`chmod +x` it after downloading). `./nob build` also writes `build/linux/rubraspice-cli` from source. The Windows `rubraspice-cli.exe` comes in a later release, also as its own file. The Linux file needs only glibc 2.34 or newer (Debian 12, Ubuntu 22.04 and later).

## Running

```sh
export SPICE_PW='...'                        # from your secret store, not typed into the script
rubraspice-cli --password-env SPICE_PW steps.txt
rubraspice-cli --password-env SPICE_PW --stdin   # one command at a time
```

| Option | Meaning |
|---|---|
| `--password-env NAME` | Read the SPICE password from the environment variable `NAME`. Without this option, the runner asks on the terminal. |
| `--stdin` | Read commands from standard input, one at a time. Each command gets its JSON line before the runner reads the next one. A failed command does not end the run. |
| `--config FILE` | The `rubraspice.ini` that holds the profiles for `connect <profile>` (default `./rubraspice.ini`). |
| `--keep-going` | Run the rest of a script after a command fails. |
| `--dry-run` | Check the script without connecting. |

The password is never accepted as an argument or as a script line. In `--stdin` mode it is never read from standard input either. The runner opens no port, pipe or other way in. Standard input is the pipe of the process that started it.

**Exit codes:**
- `0`: every command succeeded.
- `1`: a command failed. A script stops at the first failure unless you give `--keep-going`.
- `2`: usage error.
- `3`: the connection or the password failed.

## Commands

Write one command per line. A `#` starts a comment, and quoted text takes `\"` and `\\`. Coordinates are guest pixels. Durations take a unit, `500ms`, `2s` or `1m`; a bare number means milliseconds.

| Command | What it does |
|---|---|
| `connect <profile>` | Connects to a profile from `rubraspice.ini`. A profile that uses the VPN tunnel is refused. The runner has no tunnel yet, and it never falls back to a direct connection. |
| `connect <host> <port> [tls\|plain] [ca=<pem>]` | Connects to a host and port. The default is `tls`. |
| `wait-display [timeout=10s]` | Waits until the guest shows a picture. Reports `w`, `h`, `agent` and `abs_mouse`. |
| `sleep <duration>` | Waits for the given time and keeps the session alive. |
| `key <chord>` | Presses a key or chord, such as `enter`, `ctrl+alt+del` or `win+r`. Keys go down in order and come up in reverse. |
| `key-down <key>`, `key-up <key>` | Holds a key down or lets it go. |
| `type "<text>"` | Types printable ASCII on a US keyboard layout. |
| `move X Y`, `click [left\|right\|middle] X Y`, `double-click …`, `drag [button] X1 Y1 X2 Y2` | Mouse actions at guest pixels. These need the guest agent. |
| `wheel N [X Y]` | Turns the mouse wheel N steps. A negative N scrolls up. |
| `shot <file.png> [X Y W H]` | Saves the screen, or the given region, as a PNG file. |
| `wait-change [X Y W H] [timeout=10s]` | Waits until the region differs from what it was when the command started. |
| `wait-still [X Y W H] <duration> [timeout=10s]` | Waits until the region has stayed the same for the given duration. |
| `wait-pixel X Y #rrggbb [tol=N] [timeout=10s]` | Waits until a pixel has the colour, within `N` on each channel. |
| `resolution W H` | Asks the guest agent for one monitor of W × H and waits until the screen has that size. |
| `print "<text>"` | Writes a marker line to the output. |
| `disconnect` | Closes the session. |

A JSON line looks like `{"line":7,"cmd":"shot","file":"after.png","x":0,"y":0,"w":1366,"h":768,"ok":true,"ms":41}`. A failed command adds `"error":"…"`, and the same message goes to standard error.

## Example

```text
# open Notepad and type into it
connect workstation
wait-display
key win+r
wait-still 500ms timeout=5s
type "notepad"
key enter
wait-change timeout=10s
wait-still 1s timeout=10s
type "hello from the runner"
shot notepad.png
```

## Limits

- **Mouse positions** need the guest agent (spice-vdagent): with it, SPICE uses client mouse mode and positions are exact. Without it, the runner reports an error rather than guessing.
- **`type`** assumes a US keyboard layout in the guest. On another layout, some characters come out differently.
- **Linux decoding:** JPEG images and video streams (MJPEG, H.264, VP8, VP9, HEVC) are decoded with the system's FFmpeg 7 (`libavcodec.so.61`, `libavutil.so.59`, `libswscale.so.8`; on Debian and Ubuntu the `libavcodec61` and `libswscale8` packages). The runner loads them when it connects. Nothing of FFmpeg is linked into it or shipped with it. `connect` reports what it found in `"decoder"` and `"streams"`. Without FFmpeg 7, those areas keep their last picture, and `shot` says so with `"stream":"not decoded"` or `"images_not_decoded":N`. Either way, the runner asks the server for lossless LZ images, so a still screen is exact.
- **Monitors:** the runner shows and uses the first monitor only.
