# Command-Line Runner

`rubraspice-cli` drives one VM over SPICE with no window: it connects, presses keys, types text, moves and clicks the mouse, waits for the screen, and saves screenshots of a region. It prints one JSON line per command, so a shell loop, a test suite or an AI agent can read what happened. Run one process per VM to drive many VMs.

It needs only what a viewer needs: the SPICE port and its password. It needs no host admin rights, `virsh` or QMP.

**Download:** each release page has the runner as its own file, a bare executable not inside an installer or an archive: `rubraspice-cli-<version>-win-x64.exe` for Windows 10 (1903 or newer) and 11, and `rubraspice-cli-<version>-linux-x86_64` for Linux (`chmod +x` it after downloading; it needs only glibc 2.34 or newer: Debian 12, Ubuntu 22.04 and later). From source, `./nob build -target windows` and `./nob build` write them under `build/`. The commands are the same on both.

## Running

```sh
rubraspice-cli --password-file ~/.config/vm-pw steps.txt   # a file only you can read (chmod 600)
rubraspice-cli --password-file ~/.config/vm-pw --stdin     # one command at a time
```

| Option | Meaning |
|---|---|
| `--password-file FILE` | Read the SPICE password from the first line of `FILE`. The runner warns when other users can read the file. |
| `--password-fd N` | Read it from the first line of the open file descriptor `N`, such as a pipe from the calling program. |
| `--password-env NAME` | Read it from the environment variable `NAME`. Other programs of the same user can see a process's environment, so prefer a file or a descriptor. |
| `--stdin` | Read commands from standard input, one at a time. Each command gets its JSON line before the runner reads the next one. A failed command does not end the run. |
| `--config FILE` | The `rubraspice.ini` that holds the profiles for `connect <profile>` (default `./rubraspice.ini`). |
| `--audio pcm\|opus` | How the guest's sound comes. `pcm` (default): the exact samples, about 1.5 Mbit/s. `opus`: compressed, about 0.1 Mbit/s, for a slow line; recordings and `peak` then differ slightly from the original. If the server has no Opus, PCM comes. |
| `--keep-going` | Run the rest of a script after a command fails. |
| `--dry-run` | Check the script without connecting. |
| `--mcp` | Serve the Model Context Protocol on standard input and output, for AI apps. See [For AI apps](#for-ai-apps-mcp). |
| `--connect SERVER` | With `--mcp`: the one server it uses, written as after `connect` in a script. |
| `--files DIR` | With `--mcp`: allow uploads, screenshots and recordings, with files in `DIR` only. |

Give at most one of the three password options. Without any, the runner asks on the terminal. The password is never accepted as an argument or as a script line. In `--stdin` mode it is never read from standard input either. The runner opens no port, pipe or other way in. Standard input is the pipe of the process that started it.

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
| `connect ws://<host>[:port][/path]`, `connect wss://… [ca=<pem>]` | Connects through a WebSocket, as `websockify` and web consoles offer it (binary messages, subprotocol `binary`). `wss` checks the server's certificate. A URL with a user name or password is refused. |
| `status` | Reports `connected`, `up`, `w`, `h`, `agent`, `abs_mouse`, `streams` (video streams now) and `sound`. Works at any time. When a session went down, `up` is `false` and `reason` says why; `connect` then starts a new one. |
| `wait-display [timeout=10s]` | Waits until the guest shows a picture. Reports `w`, `h`, `agent` and `abs_mouse`. |
| `sleep <duration>` | Waits for the given time and keeps the session alive. |
| `key <chord>` | Presses a key or chord, such as `enter`, `ctrl+alt+del` or `win+r`. Keys go down in order and come up in reverse. |
| `key-down <key>`, `key-up <key>` | Holds a key down or lets it go. |
| `type "<text>"` | Types printable ASCII on a US keyboard layout. |
| `clip-set "<text>"` | Puts any Unicode text on the guest's clipboard, up to 1023 bytes of UTF-8. `key ctrl+v` then pastes it, which is the way to enter Korean and other non-ASCII text. |
| `clip-get [timeout=10s]` | Reports as `text` what the guest copied since the last `clip-get` or `clip-set`, and waits for a copy if there was none. |
| `upload <file> [timeout=10s]` | Sends a file to the guest through its agent, which chooses the folder (on Windows, the desktop). The timeout counts only while nothing moves. |
| `audio-stat` | Reports whether the guest is playing sound, with `rate`, `channels`, `codec` (`pcm` or `opus`), `packets`, `bytes`, `frames`, `muted` and `volume` (percent). |
| `audio-wav <file.wav> <duration>` | Records what the guest plays as a 16-bit WAV file of that length, with silence where nothing plays. Reports `frames_played` and `peak` (0 to 32768; 0 means silence). The guest's volume setting is not applied. |
| `move X Y`, `click [left\|right\|middle] X Y`, `double-click …`, `drag [button] X1 Y1 X2 Y2` | Mouse actions at guest pixels. These need the guest agent. |
| `wheel N [X Y]` | Turns the mouse wheel N steps. A negative N scrolls up. |
| `shot <file.png> [X Y W H]` | Saves the screen, or the given region, as a PNG file. |
| `record-start <file.mp4> [X Y W H] [fps=N]` | Starts recording the screen, or the given region, with the guest's sound. `fps` is 1 to 30, 15 by default. Reports `codec` and whether there is `sound`. Other commands go on working meanwhile. |
| `record-stop [timeout=60s]` | Ends the recording and waits until the file is complete. Reports `frames`, `duration_ms`, and `late`: pictures repeated because the encoder or the runner was behind. `disconnect` and the end of the script also end a recording. |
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

## For AI apps (MCP)

An AI app that supports the Model Context Protocol (MCP) can start the runner itself and use the VM through it. They talk over standard input and output: no port is opened. Register it in the app's MCP settings, for example:

```json
{
  "mcpServers": {
    "my-vm": {
      "command": "/path/to/rubraspice-cli",
      "args": ["--mcp", "--connect", "192.0.2.10 5900 tls ca=/path/to/ca.pem", "--password-file", "/path/to/vm-pw"]
    }
  }
}
```

| Tool | What it does |
|---|---|
| `screen` | A picture of the screen, or of a region. |
| `wait` | Waits until the screen, or a region, is still. |
| `click`, `key`, `type` | Mouse and keyboard. `type` with `paste` puts in any text through the guest's clipboard. |
| `clipboard` | The text the guest copied. |
| `status`, `disconnect` | The state of the connection; closing it. |
| `run` | A list of the commands above, for everything else, such as `drag` or `wheel`. |

- **You choose the server**, when you register the runner. No tool takes an address, so a text on the guest's screen cannot make the AI send the password elsewhere. For a second VM, register the runner a second time.
- **Files** are off unless you give `--files DIR`. Then the AI can upload every file in `DIR` to the guest, and create or overwrite files there. Use a folder of its own.
- **The AI acts on a real machine.** What it types and clicks happens. Keep the app's question before each tool call for a VM that matters.
- The runner connects at the first call and leaves after 5 minutes without one, unless a recording runs. No wait is longer than 60 seconds.
- It speaks the MCP revisions 2026-07-28, 2025-11-25, 2025-06-18 and 2024-11-05.

**For AI agents with a shell:** the [skill document](https://github.com/rubidus-api/rubraspice/blob/main/docs/skills/rubraspice-cli/SKILL.md) tells an agent with a shell how to work with the runner: look, act, wait, look again. Copy its folder to where your agent reads skills, such as `.claude/skills/rubraspice-cli/`.

## Limits

- **Mouse positions** need the guest agent (spice-vdagent): with it, SPICE uses client mouse mode and positions are exact. Without it, the runner reports an error rather than guessing.
- **Clipboard and files** need the guest agent and a signed-in guest desktop. The guest fetches the text at the moment of the paste, so keep the session open for a moment after `key ctrl+v`, for example with `wait-still`.
- **Sound** needs a SPICE sound device in the VM. Without one, `audio-stat` and `audio-wav` fail and say so; everything else works.
- **Recording** makes an MP4 file with H.264 video and AAC sound. On Linux it needs the `ffmpeg` program (Debian, Ubuntu: `apt install ffmpeg`). If that program has no H.264 encoder, the video is MPEG-4 Part 2, which some players refuse. Windows needs nothing more, except the Media Feature Pack on N editions.
- **A recording's size** is fixed when it starts: odd widths and heights lose one pixel, and when the guest changes its resolution, the recording ends there and `record-stop` reports it as an error. The file up to that point is good. A runner that is killed while recording leaves a file that does not play.
- **A VM without a sound device** is recorded without sound. The guest's volume setting is not applied.
- **Idle sessions** stay open: the runner answers the server and keeps the connection alive while it waits for the next command.
- **`type`** assumes a US keyboard layout in the guest. On another layout, some characters come out differently.
- **Windows:** JPEG images and video streams are decoded with what Windows has, so there is nothing to install. File names and script text are UTF-8; send UTF-8 also when PowerShell or another program writes commands to `--stdin`. Who can read the password file is not checked.
- **Linux decoding:** JPEG images and video streams (MJPEG, H.264, VP8, VP9, HEVC) are decoded with the system's FFmpeg 7 (`libavcodec.so.61`, `libavutil.so.59`, `libswscale.so.8`; on Debian and Ubuntu the `libavcodec61` and `libswscale8` packages). The runner loads them when it connects. Nothing of FFmpeg is linked into it or shipped with it. `connect` reports what it found in `"decoder"` and `"streams"`. Without FFmpeg 7, those areas keep their last picture, and `shot` says so with `"stream":"not decoded"` or `"images_not_decoded":N`. Either way, the runner asks the server for lossless LZ images, so a still screen is exact.
- **Monitors:** the runner shows and uses the first monitor only.
