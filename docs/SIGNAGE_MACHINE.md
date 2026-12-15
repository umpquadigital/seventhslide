# Setting up a signage machine

A signage machine is a computer that plays a signage program on its screens,
with nobody at it. Any computer that runs SeventhSlide can be one. It runs the
same program, started with `seventhslide --signage`.

This document sets a computer up to start as a signage machine when it starts,
to start again whenever it stops, and to update itself. To try one first, run
`seventhslide --signage` in a terminal.

## Linux

The computer needs no desktop. A system service runs SeventhSlide on the first
console through labwc, a small compositor, in place of the login prompt.

You need:

- Ubuntu 26.04 or Fedora, the server or minimal edition. The service needs
  labwc 0.7.2 or newer, and Ubuntu 24.04 has an older one.
- No desktop environment on the same computer: it and the signage machine
  would each want the screens.

1. Install SeventhSlide's package, labwc and sound:

   ```bash
   # Ubuntu
   sudo apt install ./seventhslide-ubuntu-26.04-amd64.deb labwc pipewire-audio
   # Fedora
   sudo dnf install ./seventhslide-fedora-*-x86_64.rpm labwc pipewire wireplumber pipewire-pulseaudio
   ```

2. Make the user it runs as. It must be called `signage`:

   ```bash
   sudo useradd --create-home signage
   ```

3. If the computer runs a firewall, let in TCP port 8766, and UDP port 8766
   from the local network, as for a server
   ([SERVER.md](SERVER.md#the-local-network-and-the-firewall)).

4. Start it, now and whenever the computer starts:

   ```bash
   sudo systemctl enable --now seventhslide-signage
   ```

Its screens show how to add it: on a computer of the library on the same
network, open **Settings › Sync** and choose **Add a Signage Machine…**.

On a machine with no computer of the library on its network, join it with an
invite over SSH instead:

```bash
sudo -u signage -H seventhslide --signage join CODE
```

`status`, `leave` and `quit` work the same way. The service's log is
`journalctl -u seventhslide-signage`.

A machine removed from the library plays on and says so on its status screen.
Choose **Leave…** there, or run `leave`, before it is added to a library again.

If the PIN of its status screen is forgotten, remove it and restart the service;
the status screen then asks for a new one:

```bash
sudo rm ~signage/.local/share/SeventhSlide/signage-machine/pin.json
sudo systemctl restart seventhslide-signage
```

It does not start when one of its own files in
`~signage/.local/share/SeventhSlide/signage-machine` is there but cannot be
read, or is damaged: `computer_key.pem` (its key), `machine.json` (its ids),
`sync_settings.json` (its name and settings) or `held.json` (its library). The
service's log says which and why, and the file is left as it is. Put it right or
restore it from a backup. With one moved aside, it is set up and linked again as
a new machine, or, without `sync_settings.json`, only named again.

Restarting it, from its status screen (Ctrl+Alt+S) or with
`sudo systemctl restart seventhslide-signage`, takes its screens away for a few
seconds.

### Updates on Linux

A machine set up this way updates itself, with nobody there, whatever the
computers that manage it run. It checks GitHub for the newest SeventhSlide on
its release channel once a day, and never goes back to an older one. It
downloads the release from GitHub, so it needs the internet, and installs it
at once, or between the hours set for it in **Settings › Signage**: pick the
machine, then **Edit** and **Updates**. **Release channel** there is
**Stable**, final releases only, unless set to **Beta**. With **Update
automatically** off, it installs nothing by itself: the release it finds is
shown there, and **Install** installs it at once.

A machine may so run a newer SeventhSlide than the computers that manage it.
If that version speaks a newer sync protocol, the machine takes no Sends from
them until they are updated too, and their Signage page says so.

Only a release signed with SeventhSlide's release key is installed, and only a
newer one:

- The machine's user may start two system services, by the polkit rule that
  comes with the package, and has no other rights.
- `seventhslide-signage-update.service` runs as root. It checks the release's
  signature and that it is newer, copies the package where no user can change
  it, checks the copy against the signed checksum, and installs it with
  `apt-get` or `dnf`.

If the new version does not keep running for 10 minutes in three starts, the
version it replaced is put back, and the Signage page says so. The machine does
not install that version again unless it is told to with **Install**. A
version that was not itself installed from a published release cannot be put
back.

The log of an update is `journalctl -u seventhslide-signage-update`.

Where a machine cannot update itself (it has no internet, or the Signage page
says why), install the new package by hand, and restart the service to run it:

```bash
sudo apt install ./seventhslide-ubuntu-26.04-amd64.deb   # or dnf
sudo systemctl restart seventhslide-signage
```

## macOS

A signage machine on macOS does not update itself. The Signage page says when
it needs to be, and it is updated by hand.

1. Install SeventhSlide in `/Applications`, and open it once, so macOS has
   asked what it asks.
2. Make the machine's account log in by itself (**System Settings › Users &
   Groups**), and turn off its screen saver and sleep (**Lock Screen**,
   **Energy**).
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

4. Start it, now and whenever that account logs in:

   ```bash
   launchctl bootstrap gui/$(id -u) ~/Library/LaunchAgents/com.seventhslide.signage.plist
   ```

`SEVENTHSLIDE_SIGNAGE_SERVICE` says that something starts the program again, so
**Restart** on its status screen only ends it.

To update it, quit it (`launchctl bootout gui/$(id -u)/com.seventhslide.signage`),
install the new version and start it again.

## Windows

A signage machine on Windows does not update itself. The Signage page says when
it needs to be, and it is updated by hand.

1. Install SeventhSlide.
2. Make the machine's account sign in by itself, and turn off its screen saver
   and sleep.
3. In **Task Scheduler**, create a task:
   - **General:** Run only when the user is signed in.
   - **Triggers:** At log on, of that user. Under **Repeat task every**, choose
     1 minute, for a duration of **Indefinitely**: this starts it again when it
     has stopped.
   - **Actions:** Start a program: SeventhSlide's program, with `--signage` as
     its arguments.
   - **Conditions:** nothing ticked.
   - **Settings:** If the task is already running, **Do not start a new
     instance**. Untick **Stop the task if it runs longer than**.

To update it, end the task, run the new installer and start the task again.
