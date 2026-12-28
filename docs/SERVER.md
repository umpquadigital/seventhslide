# Running a SeventhSlide server

A server is an always-on computer that keeps a copy of your synced libraries.
The computers that use a library (the main PC, a laptop at home, a volunteer's
computer) can then sync through it without having to be on at the same time.

The server is SeventhSlide itself, started with `seventhslide --server`. It
has no window and needs no screen, so a Raspberry Pi, a NAS or an old PC works
fine. On Windows the server is a separate program, `seventhslide-server.exe`;
use it wherever this guide says `seventhslide --server`.

## Before you start

You'll need:

- A computer that stays on, with enough disk space for your libraries' media.
  About 2 GB of memory is comfortable; a 1 GB Raspberry Pi is only suitable
  for small libraries.
- For computers outside the building to reach it: a forwarded port, IPv6, or
  an overlay network such as Tailscale (see
  [Reaching the server from outside](#reaching-the-server-from-outside)).

Make the server a **viewer** in every library. A viewer never writes to a
library, so someone who breaks into the server can't use it to change your
libraries. If you want to do admin work from the server, also give it the
admin key (see [Admin tasks](#admin-tasks)).

## Installing

There is no separate server package. Install SeventhSlide as usual (the deb or
rpm on Linux, the dmg on macOS, the installer "for all users" on Windows),
then set it up as a service as described in
[Running as a service](#running-as-a-service).

## Starting the server

```text
seventhslide --server [--data DIR] [--port N] [--address HOST[:PORT]]... [--name NAME] [--no-discovery]
```

| Option | Description |
| ------ | ----------- |
| `--data DIR` | The server's data folder, holding its key and libraries. Back it up. Defaults to the folder named in `/etc/seventhslide/server.json` (`%ProgramData%\SeventhSlide\server.json` on Windows), or `server` inside SeventhSlide's data folder. |
| `--port N` | The port to listen on. Default 8766. |
| `--address HOST[:PORT]` | An address where computers outside the local network can reach the server, such as `slides.example.org`. Repeat for each address. |
| `--name NAME` | The name other computers show for the server. Defaults to the computer's name. |
| `--no-discovery` | Don't announce on or listen to the local network. |

These options override the saved settings for one run only. To change settings
permanently, use the settings screen or the `settings` command.

The server logs to the terminal, or to the system log when run as a service.
Only one server can use a data folder at a time. Keep the folder on a local
disk, or a network filesystem with working file locks.

If one of the server's own files (`computer_key.pem`, `machine.json`,
`sync_settings.json` or `held.json`) is damaged or unreadable, the server
won't start and says which file is the problem. Fix its permissions or restore
it from a backup.

### Firewall

The server needs TCP port 8766 open, and UDP port 8766 from the local network
for discovery. On Fedora, with a local network of 192.168.1.0/24:

```text
sudo firewall-cmd --permanent --add-port=8766/tcp
sudo firewall-cmd --permanent --add-rich-rule='rule family="ipv4" source address="192.168.1.0/24" port port="8766" protocol="udp" accept'
sudo firewall-cmd --reload
```

A server directly on the internet, such as a rented one, should run with
`--no-discovery` and keep UDP closed.

## The settings screen

```text
seventhslide --server config
```

The settings screen is a terminal version of the Sync page in the app. It has
three pages:

- **Status**, with **Sync Now**.
- **Libraries**: joining a library, and each library's computers, invites,
  roles, admin key, size limit, admin password and recovery code.
- **Settings**: the server's name, addresses, port, upload speed cap,
  automatic syncing, discovery and address sharing.

Use the arrow keys or Tab to move, Enter to choose, `1`–`3` to switch pages and
`q` to quit. Passwords are asked for each time and never stored.

## The commands

Each command talks to the running server, except `settings`, which also works
while the server is stopped. Run them as the user that owns the data folder,
and add `--data DIR` if the server uses a non-default folder.

| Command | What it does |
|---|---|
| `seventhslide --server config` | Opens the settings screen |
| `seventhslide --server settings [NAME VALUE] [--json]` | Shows the settings, or sets one: `name`, `addresses`, `port`, `discovery`, `sync`, `upload-cap` or `sharing` |
| `seventhslide --server join [CODE]` | Joins a library with an invite code |
| `seventhslide --server status [--json]` | Shows the libraries, their computers and disk space |
| `seventhslide --server sync` | Syncs every library now |
| `seventhslide --server admin LIB ... [--yes]` | Admin work on a library (see [Admin tasks](#admin-tasks)) |
| `seventhslide --server address LIB COMPUTER\|INVITE [HOST[:PORT]...\|none]` | Sets the address the server uses to reach a computer or a pending invite |
| `seventhslide --server leave LIB [--yes]` | Stops holding a library |
| `seventhslide --server help` | Lists the commands |

`LIB` is a library id as shown by `status`, or enough of its start to be
unique. `--yes` skips the confirmation prompt, and `--json` prints JSON for
scripts.

## Adding a library

Each library needs its own invite.

1. On an editor computer, open **Settings › Sync**, click **Add** and choose
   **Invite a Viewer…**.

   If the server can't reach any computer in the library (for example, it's in
   the cloud and the editors are at home), select the invite, click **Edit…**
   and add the server's address.
2. On the server, run `seventhslide --server join` and paste the code.
3. Optionally, to do admin work on the server, select it in the list of
   computers, click **Edit…** and turn on **Holds the admin key**.

The invite code is a secret. If anyone else saw it, withdraw it and make a new
one.

## Checking status

```text
$ seventhslide --server status
Main server (SeventhSlide 1.0.0), up since 2026-10-25 09:00
  Key 80d2 11b1 822c 6df1; listening on port 8766
  Computers reach it at: slides.example.org:8766
  Data: /var/lib/seventhslide-server, 231.2 GB free of 502.4 GB

Library 3e0a5a234b1b02ada3d57e4c898b7d05
  Up to date. Last synced 2026-10-25 10:02.
  1.2 GB of media, 412 change file(s).
  Computers:
    Main PC             editor  connected now
    Laptop              editor  last heard 2026-10-24 21:13
    Stage display       viewer  not heard from here
    Main server         viewer+key  this server

Connected now: Main PC.
```

`viewer+key` is a viewer that holds the admin key. Problems with a library are
listed on lines starting with `Problem:`. The most common are:

- **The server was removed from the library**, or its key or `machine.json` was
  lost. Run `leave`, then join again with a new invite.
- **The library was shared by an earlier version of SeventhSlide**, which synced
  in another way. Put it online again on one computer, run `leave` here, then
  join with a new invite.
- **The library was changed by a newer version of SeventhSlide.** Update the
  server.
- **A change file couldn't be applied.** The message names the computer. The
  rest of the library keeps syncing, and the file is retried at each sync.

## Admin tasks

With the admin key, the server can do the same admin work as the Sync page.
Each change asks for the library's admin password, which is never stored.

```text
seventhslide --server admin LIB                         list the library's computers
seventhslide --server admin LIB invite editor           make an invite (valid 7 days; --days N, up to 30)
seventhslide --server admin LIB invite viewer
seventhslide --server admin LIB invite viewer --at far.example.org
seventhslide --server admin LIB invite signage
seventhslide --server admin LIB withdraw 3f9c           withdraw an unused invite
seventhslide --server admin LIB role "Laptop" viewer    change a computer's role
seventhslide --server admin LIB key "Bridge" on         give a viewer the admin key (off removes it)
seventhslide --server admin LIB remove "Old laptop"     remove a computer
seventhslide --server admin LIB limit 50GB              set the size limit (or none)
seventhslide --server admin LIB password                set a new admin password
seventhslide --server admin LIB password --recovery     ... using the recovery code
seventhslide --server admin LIB recovery                make a new recovery code
```

## Leaving a library

`seventhslide --server leave LIB` stops syncing the library and moves the
server's copy to the `left` folder in the data folder. Also remove the server
from the library's member list (`admin LIB remove "Main server"` or from an
editor), or the other computers will keep looking for it.

## When a library waits

Some things can only come from a computer that can edit the library. `status`
says what a library waits for:

- **Waiting for another computer that can edit this library.** Something is
  missing that no connected computer can send. Open SeventhSlide on an editor.
- **Some changes are only on "NAME", which only views this library.** The
  editor that made them is gone. Make NAME an editor to get them.
- **This library was put back from an older copy.** Its folder was restored
  from a backup. Run `leave`, then join again with a new invite. The server's
  copy stays in the `left` folder: open it in SeventhSlide to recover anything
  from it.

Computers that have been out of contact, for however long, merge their changes
when they reconnect.

## Reaching the server from outside

All traffic is encrypted and both sides authenticate with their keys, so no
certificate or domain is needed. Only computers on a library's member list, or
holding an invite, are let in.

**Port forwarding.** Give the server a fixed local address, forward TCP port
8766 to it, and pass your public address or a dynamic DNS name (DuckDNS, No-IP
and so on) with `--address`.

**IPv6.** Allow incoming TCP 8766 to the server's IPv6 address on your router.
Without `--address`, the server advertises its stable global IPv6 addresses,
but a DNS name is more reliable.

**Tailscale or similar.** Install it on the server and each computer, and pass
the server's Tailscale name with `--address`.

A regular SeventhSlide with a window can be reached the same way: forward the
port and fill in **Routable address** on its Sync page. A computer reachable
from the internet should be a viewer.

### Upload speed cap

The upload speed cap limits the media sent to computers outside the local
network, for example to leave room for a livestream. Set it on the Sync page,
on the settings screen, or with `settings upload-cap 5` (in Mbit/s).

### Address sharing

Computers that sync through the server may be introduced to each other so they
can sync directly. To prevent this for a computer, turn off **Share this
computer's address**, or run `settings sharing off` on the server.

## Running as a service

### Linux

The deb and rpm packages install `seventhslide-server.service`, turned off. If
you installed with `cmake --install` instead, first copy
`seventhslide-server.service` and `seventhslide.slice` from `packaging/server`
in the repository to `/etc/systemd/system/`, and change
`/usr/bin/seventhslide` in the unit's `ExecStart` to
`/usr/local/bin/seventhslide`.

```text
sudo useradd --system --home-dir /var/lib/seventhslide-server --shell /usr/sbin/nologin seventhslide
sudo mkdir -p /etc/seventhslide
echo '{"data": "/var/lib/seventhslide-server"}' | sudo tee /etc/seventhslide/server.json >/dev/null
sudo systemctl enable --now seventhslide-server
journalctl -u seventhslide-server -f               # follow the log
sudo -u seventhslide seventhslide --server config  # open the settings screen
```

Run the commands as the `seventhslide` user, as in the last line. The unit
sets `ProtectHome=yes`, so SeventhSlide and its Qt libraries must be installed
outside home folders.

A unit of the same name in `/etc/systemd/system/` takes the package's place. If
you copied one there before installing a package, remove it, then run
`sudo systemctl daemon-reload` and `sudo systemctl reenable seventhslide-server`.

The unit runs the server in `seventhslide.slice`, which gets less of a busy
processor than other services and users' sessions, and all of an idle one (the
same for the disk, where its scheduler supports weights, as BFQ does). On a
signage machine this puts playback first (see
[SIGNAGE_MACHINE.md](SIGNAGE_MACHINE.md#a-server-on-the-same-machine)).

### macOS

Copy `com.seventhslide.server.plist` and `server.json` from `packaging/server`,
and `packaging/macos/seventhslide`, from the repository.

1. Install SeventhSlide in /Applications. Open it once (Control-click, then
   **Open**), since it isn't signed with a Developer ID.
2. Create the user, folders and job:

   ```text
   sudo sysadminctl -addUser _seventhslide -fullName "SeventhSlide server" -UID 450 -roleAccount
   sudo mkdir -p "/Library/Application Support/SeventhSlide Server" /Library/Logs/SeventhSlide
   sudo chown _seventhslide "/Library/Application Support/SeventhSlide Server" /Library/Logs/SeventhSlide
   sudo chmod 700 "/Library/Application Support/SeventhSlide Server"
   sudo mkdir -p /etc/seventhslide
   sudo cp server.json /etc/seventhslide/
   sudo cp com.seventhslide.server.plist /Library/LaunchDaemons/
   ```

3. In `/etc/seventhslide/server.json`, set `"data"` to
   `/Library/Application Support/SeventhSlide Server`.
4. Put the `seventhslide` command on the PATH, start the job and open the
   settings screen:

   ```text
   sudo cp seventhslide /usr/local/bin/
   sudo launchctl bootstrap system /Library/LaunchDaemons/com.seventhslide.server.plist
   sudo -u _seventhslide seventhslide --server config
   ```

The log is `/Library/Logs/SeventhSlide/server.log`. To stop the server, run
`sudo launchctl bootout system/com.seventhslide.server`.

If the macOS firewall is on:

```text
sudo /usr/libexec/ApplicationFirewall/socketfilterfw --add /Applications/SeventhSlide.app
sudo /usr/libexec/ApplicationFirewall/socketfilterfw --unblockapp /Applications/SeventhSlide.app
```

### Windows

Install SeventhSlide for all users, then create a Task Scheduler task:

1. **Create Task**, named "SeventhSlide server". Choose **Run whether user is
   logged on or not**, with an account made for the server.
2. **Triggers:** At startup.
3. **Actions:** Start a program,
   `C:\Program Files\SeventhSlide\seventhslide-server.exe`, with the arguments
   `--data C:\SeventhSlideServer`.
4. **Settings:** untick "Stop the task if it runs longer than", and tick "If
   the task fails, restart every 1 minute".

Open the firewall from an administrator Command Prompt:

```text
netsh advfirewall firewall add rule name="SeventhSlide server (TCP)" dir=in action=allow protocol=TCP localport=8766
netsh advfirewall firewall add rule name="SeventhSlide server (UDP)" dir=in action=allow protocol=UDP localport=8766 remoteip=localsubnet
```

Run the commands as the same account. To avoid passing `--data` each time, put
`{"data": "C:\\SeventhSlideServer"}` in `%ProgramData%\SeventhSlide\server.json`.

## Moving or restoring a server

Everything the server needs is in its data folder. To move it, stop the
server, copy the folder to the new computer, and start it there. If the data
folder is lost, set up a new server, invite it to each library, and remove the
old one from each member list.

To change the server's address, run it with both the old and the new
`--address` until `status` shows every computer has connected since, then drop
the old one. A computer that missed the change can be given the new address on
its Sync page (**Edit…** on the server's entry).

## Updating

On Linux, installing the new deb or rpm restarts the server's service on the
new version if it is running, and so do a signage machine's own updates on the
same computer. A server started any other way, and one on macOS or Windows,
has to be stopped, updated and started again by hand.

If a release changes the sync protocol, every computer in the library must be
updated before they will sync with each other again.
