# Guest and Host Setup

RubraSpice's extra features need the VM to be prepared. Clipboard, file upload and auto-resize need an agent installed in the **guest**. Sound and the shared folder need devices that the **host** attaches to the VM. **M** → *Help: Guest Setup...* on the viewer toolbar opens the **Guest Setup** window, which shows every second what works in the current session and what is missing, and carries the same instructions as this chapter as a topic list (Overview, Downloads, Windows guest, Linux guest, Shared folder, Sound, Video streaming, Host, Messages & Log). Links in the window open in the browser when clicked and can be copied by selecting them and pressing `Ctrl+C`.

| Feature | Needs | Where |
|---|---|---|
| Clipboard (*Clipboard Sync*), file upload (*Upload Files*, drag and drop), auto-resize (**Fit** menu) | SPICE `vdagent` | guest (virtio-win guest tools) |
| Shared folder (*Open the Shared Folder*) | `spice-webdavd` service + `org.spice-space.webdav.0` port | guest + host |
| Sound playback / microphone | Intel HDA sound device (SPICE audio backend) | host |
| Display | QXL or virtio-gpu (2D) | guest driver |
| Smoother video transfer | SPICE `streaming-video=filter` (+ GStreamer on the server for H.264 etc.) | host |
| USB device redirection (**USB Devices...**) | UsbDk | this PC, where RubraSpice runs |

## Download links

All are direct links to the official download sites (the newest versions when this edition was made; links with `latest` always point to the newest).

**Install inside a Windows guest**

| File | Purpose | Link |
|---|---|---|
| `virtio-win-guest-tools.exe` | all virtio drivers + QXL + QEMU guest agent + SPICE vdagent (recommended) | <https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/stable-virtio/virtio-win-guest-tools.exe> |
| `virtio-win.iso` | the same drivers as a CD-ROM (disk and network drivers during Windows setup) | <https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/stable-virtio/virtio-win.iso> |
| newest virtio-win (less tested) | for new Windows versions | <https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/latest-virtio/> |
| `spice-guest-tools-latest.exe` | older all-in-one from spice-space.org (QXL + vdagent) | <https://www.spice-space.org/download/windows/spice-guest-tools/spice-guest-tools-latest.exe> |
| `spice-vdagent-x64-0.10.0.msi` | vdagent only (x86: `x64` → `x86` in the file name) | <https://www.spice-space.org/download/windows/vdagent/vdagent-win-0.10.0/spice-vdagent-x64-0.10.0.msi> |
| `QxlWddmDod_0.21.0.0_x64.msi` | QXL display driver only | <https://www.spice-space.org/download/windows/qxl-wddm-dod/qxl-wddm-dod-0.21/QxlWddmDod_0.21.0.0_x64.msi> |
| `spice-webdavd-x64-latest.msi` | shared-folder service (x86: `x86`) | <https://www.spice-space.org/download/windows/spice-webdavd/spice-webdavd-x64-latest.msi> |

**Install on this PC, where RubraSpice runs (not the guest)**

| File | Purpose | Link |
|---|---|---|
| `UsbDk_1.0.22_x64.msi` | needed by **USB Devices...** to pass USB devices to the guest (32-bit Windows: `x86`) | <https://www.spice-space.org/download/windows/usbdk/UsbDk_1.0.22_x64.msi> |

Full listings: <https://www.spice-space.org/download/windows/> · <https://www.spice-space.org/download.html> · <https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/>

Linux guests use distribution packages instead (see Linux guest below).

A new guest without an agent cannot receive files from RubraSpice. Attach `virtio-win.iso` to the VM as a CD-ROM, or download from the links above inside the guest if it has network access. Once vdagent runs, drop an installer onto the viewer and it lands in the guest user's **Downloads** folder.

## Windows 10 / 11 guest

### 1. During Windows setup (only if the VM disk or network is virtio)

Windows has no virtio driver built in, so setup finds no disk.

1. Attach `virtio-win.iso` as a second CD-ROM. TrueNAS: *Virtual Machines → (VM) → Devices → Add → CD-ROM*.
2. At "Where do you want to install Windows?", click **Load driver → Browse** and pick the folder for your Windows version on the virtio CD:

   | Folder | Device |
   |---|---|
   | `vioscsi\w11\amd64` | virtio-scsi disk |
   | `viostor\w11\amd64` | virtio-blk disk |
   | `NetKVM\w11\amd64` | virtio network (can wait) |

   Use `w10` for Windows 10 and `2k22`/`2k25` for Windows Server.

With a SATA (AHCI) disk and e1000 network, skip this step.

### 2. After installation

1. Open the virtio CD in Explorer and run `virtio-win-guest-tools.exe` (or download it inside the guest from the link above). It installs the virtio drivers (storage, NetKVM, serial, balloon, input, GPU), the QXL display driver, the QEMU guest agent and SPICE vdagent. Accept the driver prompts and reboot if asked.
2. Reconnect RubraSpice. *SPICE vdagent* in **Guest Setup** turns `[ OK ]` and **M** → *Clipboard Sync* becomes available.

### 3. Check (administrator PowerShell)

```powershell
Get-Service | Where-Object { $_.Name -match 'spice|qemu|vdagent' } | Format-Table Name,DisplayName,Status
```

The SPICE agent service must be *Running*. Device Manager should show no yellow marks, and *Red Hat QXL controller* (or *Red Hat VirtIO GPU DOD*) under Display adapters.

### 4. What you get

- Clipboard both ways (**M** → *Clipboard Sync*): UTF-8 text and PNG pictures.
- **M** → *Upload Files to the Guest...* and drag and drop: files are saved to the guest user's **Downloads** folder (agents older than late 2019 use the Desktop).
- The guest resolution following the window (**Fit** → *Guest Resolution Follows the Window*) or a fixed one (**Res.**). QXL and virtio-gpu are 2D only.
- Guest-to-host files go through the shared folder (**M** → *Open the Shared Folder*).

### 5. Troubleshooting

- **M** → *Clipboard Sync* stays grey: the agent is not running. Restart the SPICE agent service, or sign out and in. `[vdagent] Disconnected` then `[vdagent] Connected` in the log right after a sign-in is normal.
- The resolution does not follow the window: check the QXL/virtio-gpu driver in Device Manager and choose **Fit** → *Guest Resolution Follows the Window*.
- A device with a yellow mark: *Update driver → Browse my computer → the virtio CD*.

## Linux guest

The drivers (virtio, QXL, virtio-gpu, HDA sound) are in the kernel; only the user-space agents are needed.

### 1. Install

| Distribution | Command |
|---|---|
| Debian / Ubuntu | `sudo apt install spice-vdagent spice-webdavd qemu-guest-agent` |
| Fedora / RHEL / Rocky / Alma | `sudo dnf install spice-vdagent spice-webdavd qemu-guest-agent` |
| openSUSE | `sudo zypper install spice-vdagent qemu-guest-agent` |
| Arch | `sudo pacman -S spice-vdagent qemu-guest-agent phodav` |

`spice-webdavd` comes from the phodav project; where no `spice-webdavd` package exists, look for phodav.

### 2. Enable

```bash
sudo systemctl enable --now spice-vdagentd
sudo systemctl enable --now spice-webdavd      # shared folder
sudo systemctl enable --now qemu-guest-agent
```

The per-user agent (`spice-vdagent`) starts with the desktop session: sign out and in once after installing.

### 3. Check

```bash
ls /dev/virtio-ports/
systemctl status spice-vdagentd
```

`com.redhat.spice.0` (the vdagent port) must be there; `org.spice-space.webdav.0` is there when the VM has the shared-folder port. Then reconnect RubraSpice: *SPICE vdagent* turns `[ OK ]`.

### 4. Desktop notes

- Clipboard and auto-resize are most reliable in an X11 (Xorg) session. On Wayland they depend on the desktop and its version; if clipboard sync is on but pasting fails, pick the Xorg session at the login screen.
- Files sent with *Upload Files* or drag and drop go to the user's Downloads folder (the XDG download directory).
- Shared folder: GNOME Files lists "Spice client folder" under *Other Locations*; or open `dav://localhost:9843/` in the file manager, or run `gio mount dav://localhost:9843/`.
- Sound: PipeWire or PulseAudio picks up the HDA device by itself.

## Host: working on TrueNAS SCALE 25.10

The sound device, the shared-folder port and video streaming are all part of the VM definition, so they are changed on the host. The TrueNAS VM device menu has none of them, so add QEMU arguments through the VM's `command_line_args` (API `vm.update`). XML changed with `virsh edit` is lost when TrueNAS regenerates the definition. Some legacy VMs created on 25.04 are Incus-based, and these steps do not apply to them.

Every change follows the same order: **back up → append → check → restore if needed**.

### Preparation

Run as root in the TrueNAS Shell or over SSH, in **bash**, and keep using the same shell. Shut the VM down cleanly (the QEMU process must end; sleep or hibernate is not enough).

```bash
bash
umask 077
# TrueNAS uses its own libvirt socket
export LIBVIRT_DEFAULT_URI='qemu+unix:///system?socket=/run/truenas_libvirt/libvirt-sock'

midclt call vm.query | jq '.[] | {id,name,command_line_args}'   # numeric ID, existing extra arguments
virsh list --all                                                  # domain name

VM_ID=15                 # example: change it
DOMAIN='15_vm_example'   # example: must be the same VM
```

### Backup

The command stops if the VM is not found and never overwrites an existing backup. If it fails, do not go on.

```bash
BACKUP="/root/vm${VM_ID}-args-backup.json"
(
  set -euo pipefail
  set -o noclobber
  midclt call vm.query | jq -ce --argjson id "$VM_ID" '
    [.[] | select(.id == $id)]
    | if length != 1 then error("VM not found") else .[0] | {command_line_args} end
  ' > "$BACKUP"
)
jq . "$BACKUP"
```

The backup holds only the extra arguments; it is not a backup of the whole VM or its disks.

### Append

Put the arguments from one of the sections below in `EXTRA` and append them after the existing ones, which stay as they are. If the same device or a `-spice` option is already there, review it instead of adding a duplicate.

```bash
NEW=$(midclt call vm.query | jq -ce --argjson id "$VM_ID" --arg x "$EXTRA" '
  .[] | select(.id == $id) | {command_line_args}
  | .command_line_args += (if .command_line_args == "" then $x else " " + $x end)
')
midclt call vm.update "$VM_ID" "$NEW"
midclt call vm.query | jq -r --argjson id "$VM_ID" '.[] | select(.id == $id) | .command_line_args'
midclt call vm.start "$VM_ID"
```

## Host: adding a sound device

Sound is not a guest driver problem: the VM definition must contain a sound device. Without one, RubraSpice logs the following at connect, and the **Guest Setup** checklist says the same:

```text
[Playback] The VM has no SPICE sound device; add one on the host (M > Help: Guest Setup, 3 and 5)
```

Arguments for a Q35 machine (`pc-q35-*`):

```bash
EXTRA='-audiodev spice,id=spiceaudio -device ich9-intel-hda,id=spicehda,bus=pcie.0,addr=0x1b -device hda-duplex,bus=spicehda.0,audiodev=spiceaudio'
```

`hda-duplex` provides both playback and the microphone. **Keep `bus=pcie.0,addr=0x1b`.** Without a fixed address the HDA controller can take the QXL display's `00:01.0` slot and the VM does not start:

```text
PCI: slot 1 function 0 not available for qxl-vga, in use by ich9-intel-hda,id=spicehda
```

Check that `00:1b.0` is free first (it differs per VM):

```bash
virsh dumpxml "$DOMAIN" | grep "address type='pci'" | grep "bus='0x00'"
```

If the XML already has `<audio id='1' type='spice'/>`, do not create a second `-audiodev`; use the existing backend id (often `audio1`) in `audiodev=`.

Check:

- Host: `virsh qemu-monitor-command "$DOMAIN" --hmp 'info pci'` lists the HDA controller. Devices added as arguments may not appear as `<sound>` in `virsh dumpxml`.
- Guest: Device Manager shows *High Definition Audio Device* (Windows' built-in driver).
- RubraSpice: enable *Audio Playback (WASAPI)* (and *Mic Recording (WASAPI)* for the microphone) in **Settings** and reconnect; the log shows `[Playback] Connected`.

### Plain libvirt

Outside TrueNAS, define it in XML. Do not use the arguments and the XML together.

```xml
<sound model='ich9'>
  <codec type='duplex'/>
  <audio id='1'/>
  <address type='pci' domain='0x0000' bus='0x00' slot='0x1b' function='0x0'/>
</sound>
<audio id='1' type='spice'/>
```

## Host: adding the shared-folder port

The shared folder (**M** → *Open the Shared Folder*) shows a folder of the PC running RubraSpice to the guest as a network drive. It is not a TrueNAS dataset share; for plain host–VM file sharing, SMB is simpler. The VM needs an `org.spice-space.webdav.0` port and the guest needs `spice-webdavd`. Without the port, RubraSpice logs:

```text
[WebDAV] The VM has no org.spice-space.webdav.0 port; add it on the host (M > Help: Guest Setup, 2 and 5)
```

libvirt XML (inside `<devices>`, needs a virtio-serial controller):

```xml
<channel type='spiceport'>
  <source channel='org.spice-space.webdav.0'/>
  <target type='virtio' name='org.spice-space.webdav.0'/>
</channel>
```

As QEMU arguments (**not yet verified on TrueNAS**: check the real virtio-serial controller id and a free port number with `info qtree` and adjust):

```bash
EXTRA='-chardev spiceport,id=spicewebdav,name=org.spice-space.webdav.0 -device virtserialport,bus=virtio-serial0.0,nr=3,chardev=spicewebdav,name=org.spice-space.webdav.0'
```

Take a fresh backup before trying them, so that on failure you can go back to the value with sound only.

In the guest, install `spice-webdavd` from **SPICE downloads** and check the services in an administrator PowerShell:

```powershell
Get-Service | Where-Object { $_.Name -match 'spice|webdav|WebClient' } | Format-Table Name,Status
Set-Service -Name WebClient -StartupType Automatic; Start-Service WebClient
```

In RubraSpice **Settings**, check *Enable WebDAV folder sharing*, pick the shared folder (clear *Read-only share* if the guest should write), and reconnect. If no drive appears, map it in the guest (`localhost` is the guest itself):

```cmd
net use Z: http://localhost:9843/ /persistent:no
```

Share a dedicated folder, not your whole home folder.

## Host: video streaming (`streaming-video=filter`)

With its default `streaming-video=off`, QEMU's SPICE server creates no video streams: a playing video is sent as a series of still images, which is heavy and stutters. With `filter`, it finds fast-changing areas such as a video and compresses them as a stream. The stream codec (MJPEG, H.264, VP8, VP9, HEVC) is settled as described under *Codec negotiation* below.

This optimizes how the screen is **sent**; it is not GPU acceleration in the guest. The guest's browser still decodes the video on the guest CPU, and Direct3D performance or 60 FPS is not guaranteed. The compression is lossy, and the effect depends on the content, CPU and network.

```bash
EXTRA='-spice streaming-video=filter'
```

QEMU normally merges several `-spice` options into one (check it after start as shown below), so this adds to the existing SPICE port and password settings. Do not repeat the port, address or password here. If the extra arguments already contain `-spice` or `streaming-video`, review them instead of appending.

| Value | Behavior | Use |
|---|---|---|
| `off` (default) | no video stream detection | static documents, baseline |
| `filter` | streams only areas that pass extra checks | general work, web |
| `all` | treats more fast-changing areas as streams | try for video-heavy use |

To change the value, restore the backup and add the new one; do not append twice.

Check:

- Host: after start, look at the real `-spice` arguments. The output can contain the password: do not share it.


```bash
virsh domxml-to-native qemu-argv --domain "$DOMAIN" | tr ' ' '\n' | grep -A1 -- '^-spice$'
```

The argument being there shows the setting was passed on, not that streams are actually created.
- RubraSpice: while a video plays, the log shows `[Video] Stream started: …` and the frame counts on the `Video Streams` line of **Session Info** rise. No such line means streaming is off on the host (or the area is too small for `filter`), or the setting was not applied.
- At the same resolution and network, compare video stutter, quality, bandwidth and host QEMU CPU use before and after; restore if nothing improves.

### Codec negotiation: when H.264 and the others are used

The server encodes and RubraSpice decodes. At connect, RubraSpice tells the server which codecs this PC can decode (`MULTI_CODEC`) and sends its order of preference (`PREFERRED_VIDEO_CODEC_TYPE`).

| Codec | RubraSpice decoder | Notes |
|---|---|---|
| MJPEG | Windows WIC | always available; the SPICE server's own encoder |
| H.264 | Media Foundation (*Microsoft H264 Video Decoder MFT*) | built into Windows; first choice |
| VP9, VP8 | Media Foundation (*VP9 Video Extensions*) | Microsoft Store extension (usually preinstalled) |
| HEVC | Media Foundation (*HEVC Video Extensions*) | only when the Store extension is present |

The order is H.264 > VP9 > VP8 > HEVC > MJPEG; codecs without a decoder on this PC are neither announced nor asked for. When frames of a codec fail to decode three times without one success, RubraSpice drops that codec and asks for the next one.

For the server to send H.264, VP8, VP9 or HEVC, its SPICE server (`libspice-server`) must be built with **GStreamer** and the encoder plugin must be installed. Otherwise every stream is MJPEG whatever the client prefers. Even MJPEG streams are lighter than a series of still images.

#### Checking whether the server uses GStreamer

**From RubraSpice's log (most reliable)**: play a video in a VM with streaming on.

| Log | Meaning |
|---|---|
| `[Video] Client decoders: H.264, VP9, VP8, HEVC, MJPEG (…)` | the codecs this PC can decode |
| `[Video] Preferred stream codecs sent: H.264 > VP9 > VP8 > HEVC > MJPEG` | the order asked of the server |
| `[Video] Server takes no codec preference (older SPICE server)…` | an old server picks the codec itself (usually MJPEG) |
| `[Video] Stream started: H.264 1280x720` | a stream with its codec and size (logged on changes) |
| `[Video] Server encodes H.264: its SPICE server has GStreamer encoders` | the server uses GStreamer encoders (certain) |
| `[Video] Server sent MJPEG although H.264 was preferred: …` | the server likely has no GStreamer encoder for that codec (built without GStreamer, plugin missing, or limited by its `video-codecs` option) |
| `[Video] H.264 decoder: Microsoft H264 Video Decoder MFT (Media Foundation)` | the decoder used on this PC |
| `[Video] H.264 frames cannot be decoded here; asking the server for VP9 instead` | decoding failed, so another codec was asked for |

In **Session Info**, the `Video:` line shows the decoders, the codec asked for first and the server verdict (`has GStreamer encoders` / `sends MJPEG only (likely no GStreamer encoder)` / `unknown until a video stream starts`); the `Video Streams:` line shows how many streams started, the last one, and the frames per codec. *Video streams* in the **Guest Setup** status says the same.

**On the host directly**:

```bash
# Does the SPICE server library link GStreamer?
ldd "$(ldconfig -p | awk '/libspice-server.so.1 /{print $NF; exit}')" | grep -i gst
# Installed encoder plugins (x264 or openh264 -> H.264, vpx -> VP8/VP9)
ls /usr/lib/x86_64-linux-gnu/gstreamer-1.0/ | grep -iE 'x264|openh264|vpx|va|qsv|nvcodec'
```

`libgst…` in the first output means the SPICE server was built with GStreamer support; the second must list an encoder plugin for that codec to be sent. To pin the server's order, add for example `video-codecs=gstreamer:h264;spice:mjpeg` to the `-spice` options (the value contains `;`, so check how TrueNAS's `command_line_args` passes it before relying on it). TrueNAS is an appliance: do not install packages on it. Without GStreamer encoders on the server, MJPEG is the best available.

## Undoing the change

Shut the VM down and restore the backup. Arguments added after the backup are removed too, so note the current value first if you need it.

```bash
midclt call vm.update "$VM_ID" "$(jq -ce '{command_line_args}' "$BACKUP")"
midclt call vm.start "$VM_ID"
```

Do not edit the TrueNAS configuration database directly. Check the real arguments again after restarting the VM or updating TrueNAS. Do not expose SPICE or WebDAV ports to the public internet; from outside, use a VPN or an SSH tunnel.

## Reading the log

| Messages & Log | Meaning |
|---|---|
| `[Playback] The VM has no SPICE sound device` | no sound device on the host → add one |
| `[Record] The VM has no SPICE sound input` | no capture codec → use `hda-duplex` |
| `[WebDAV] The VM has no org.spice-space.webdav.0 port` | no shared-folder port → add it |
| `[Playback]`/`[Record]`/`[WebDAV]` … `server closed connection before sending SPICE RedLink greeting` | same as above, from a server that sent no channel list |
| `Failed to connect socket to '/var/run/libvirt/libvirt-sock'` (host) | `LIBVIRT_DEFAULT_URI` was not set in this shell |
| `[EINVAL] vm_update: Input should be a valid dictionary` (host) | the JSON passed was empty (usually a missing backup file); nothing changed, query the saved value again |
| `[Video] …` | see the *Codec negotiation* table above |
| `[vdagent] Disconnected` then `[vdagent] Connected` | the guest agent restarted (sign-in, user switch, update); normal, and the clipboard comes back |

## References

- [TrueNAS SCALE 25.10 — Virtual Machines](https://www.truenas.com/docs/scale/25.10/scaletutorials/virtualmachines/)
- [TrueNAS API v25.10 — `vm.update`](https://api.truenas.com/v25.10/api_methods_vm.update.html)
- [QEMU — Invocation (`-audiodev`)](https://www.qemu.org/docs/master/system/invocation.html)
- [libvirt — Domain XML format](https://www.libvirt.org/formatdomain.html)
- [QEMU SPICE implementation — `qemu_spice_opts`](https://github.com/qemu/qemu/blob/master/ui/spice-core.c)
- [SPICE User Manual — Folder sharing, Host Video Encoding](https://spice.pages.freedesktop.org/spice-space/spice-user-manual.html)
- [spice-webdavd for Windows downloads](https://www.spice-space.org/download/windows/spice-webdavd/)
