# Setting up a signage machine

A signage machine is a computer that plays signage programs on its screens
with nobody at it. Any computer that runs SeventhSlide can be one, by starting
it with `seventhslide --signage`.

This guide sets a computer up to start as a signage machine on boot and
restart if it stops. To try it out first, just run `seventhslide --signage` in
a terminal.

## Linux

On Linux the machine needs no desktop. A system service runs SeventhSlide on
the first console through labwc, a small Wayland compositor, in place of the
login prompt. Linux machines also update themselves.

Requirements:

- Ubuntu 26.04 or Fedora, server or minimal edition. labwc 0.7.2 or newer is
  needed, which rules out Ubuntu 24.04.
- No desktop environment installed, since it would compete for the screens.

1. Install SeventhSlide, labwc and audio:

   ```bash
   # Ubuntu
   sudo apt install ./seventhslide-ubuntu-26.04-amd64.deb labwc pipewire-audio
   # Fedora
   sudo dnf install ./seventhslide-fedora-*-x86_64.rpm labwc pipewire wireplumber pipewire-pulseaudio
   ```

2. Create the `signage` user (the name must be exactly this):

   ```bash
   sudo useradd --create-home signage
   ```

3. If the computer runs a firewall, open the same ports as for a server (see
   [SERVER.md](SERVER.md#firewall)).

4. Enable and start the service:

   ```bash
   sudo systemctl enable --now seventhslide-signage
   ```

The screen then explains how to add the machine: on a computer in the library,
on the same network, open **Settings › Sync** and choose **Add a Signage
Machine…**.

If no computer in the library is on the same network, join with an invite over
SSH instead:

```bash
sudo -u signage -H seventhslide --signage join CODE
```

The `status`, `leave` and `quit` commands work the same way. The log is
`journalctl -u seventhslide-signage`.

To rename a machine, open **Settings › Signage** on an editor connected to it,
pick the machine, then **Edit › General**.

To take a machine out of its library, open **Settings › Sync** on an editor, pick
the machine and choose **Remove**. Once the machine hears of it, it stops playing
and its screen shows how to add it to a library again.

A machine that was linked by an earlier version, which synced in another way,
goes on playing its program but gets nothing new. `status` says so. Add it again
from **Settings › Sync** like a new machine: it shows the code in place of its
program, then plays on. Its screens have to be set up again before a program is
sent to it.

If one of the machine's own files in
`~signage/.local/share/SeventhSlide/signage-machine` is damaged, it won't start,
and the log names the file. Fix or restore it. Deleting `computer_key.pem`,
`machine.json` or `held.json` makes it a new machine that has to be added again.

### Updates

A Linux signage machine checks GitHub once a day and installs newer releases
by itself, so it needs internet access. It only installs releases signed with
SeventhSlide's release key, and never goes back to an older version.

To change how it updates, open **Settings › Signage** on an editor, pick the
machine, then **Edit › General**. There you can choose the release channel
(Stable or Beta), the hours it may install in, or turn off automatic updates
and use **Install** instead.

If a new version doesn't run for 10 minutes within three starts, the previous
version is restored and the Signage page says so.

The update log is `journalctl -u seventhslide-signage-update`. If the machine
can't update itself, install the package by hand and restart the service:

```bash
sudo apt install ./seventhslide-ubuntu-26.04-amd64.deb   # or dnf
sudo systemctl restart seventhslide-signage
```

### A server on the same machine

A signage machine that is always on can also be a library's server: the same
program, run a second time as its own service. Set the server up as in
[SERVER.md](SERVER.md#linux), then give it its own port and name, since both
use 8766 and the computer's name by default. The machine keeps 8766, so the
server's first start may fail until you do:

```bash
sudo systemctl stop seventhslide-server
sudo -u seventhslide seventhslide --server settings port 8767
sudo -u seventhslide seventhslide --server settings name "Lobby server"
sudo systemctl start seventhslide-server
```

If the server took 8766 before the machine ever started, restart the machine
too. Open TCP port 8767 in the firewall, and forward it if the server is
reached from outside. Both share UDP port 8766. With their own ports, either
can start first.

Each already has its own data folder: `/var/lib/seventhslide-server` for the
server, `~signage` for the machine. The server keeps every library's media,
the machine only what its programs play, so size the disk for the server.

The machine's updates, and going back from one, restart the server too, so the
two always run the same version. The server is away while it restarts: usually
a few seconds, up to two minutes if it is finishing a library. A server started
any other way than its service isn't restarted. The server runs behind
playback: when the processor is busy, the screens come first.

## macOS

macOS signage machines don't update themselves. The Signage page shows when one
needs updating.

1. Install SeventhSlide in `/Applications` and open it once to get past
   macOS's first-launch prompts.
2. Set the machine's account to log in automatically (**System Settings ›
   Users & Groups**), and turn off the screen saver and sleep.
3. In that account, save this as
   `~/Library/LaunchAgents/com.seventhslide.signage.plist`:

   ```xml
   <?xml version="1.0" encoding="UTF-8"?>
   <!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
   <plist version="1.0">
   <dict>
     <key>Label</key><string>com.seventhslide.signage</string>
     <key>ProgramArguments</key>
     <array>
       <string>/Applications/SeventhSlide.app/Contents/MacOS/SeventhSlide</string>
       <string>--signage</string>
     </array>
     <key>EnvironmentVariables</key>
     <dict><key>SEVENTHSLIDE_SIGNAGE_SERVICE</key><string>1</string></dict>
     <key>KeepAlive</key><true/>
     <key>LimitLoadToSessionType</key><string>Aqua</string>
   </dict>
   </plist>
   ```

4. Start it:

   ```bash
   launchctl bootstrap gui/$(id -u) ~/Library/LaunchAgents/com.seventhslide.signage.plist
   ```

To update, stop it with
`launchctl bootout gui/$(id -u)/com.seventhslide.signage`, install the new
version and start it again. Stop a server on the same computer too and start it
again afterwards, so the two run the same version
([SERVER.md](SERVER.md#macos)).

## Windows

Windows signage machines don't update themselves. The Signage page shows when
one needs updating.

1. Install SeventhSlide.
2. Set the machine's account to sign in automatically, and turn off the screen
   saver and sleep.
3. In **Task Scheduler**, create a task:
   - **General:** Run only when the user is signed in.
   - **Triggers:** At log on, for that user, repeating every 1 minute
     indefinitely (this restarts it if it stops).
   - **Actions:** Start SeventhSlide's program with the argument `--signage`.
   - **Conditions:** nothing ticked.
   - **Settings:** If the task is already running, **Do not start a new
     instance**. Untick **Stop the task if it runs longer than**.

To update, end the task, run the new installer and start the task again. End a
server's task on the same computer too and start it again afterwards, so the
two run the same version ([SERVER.md](SERVER.md#windows)).
