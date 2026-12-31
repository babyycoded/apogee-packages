# apogee-privacy: what has been checked

26 December 2026, an installed Apogee in QEMU: kernel 7.3.6-1-apogee, 3 GB of memory, PC name `test-pc`.

The Wi-Fi is virtual (`mac80211_hwsim`), an access point with a password. The router, its DNS and the way out live in a separate network namespace of the same VM. `tcpdump` runs on the router's side and sees every packet of the PC. A program of our own waited for incoming connections: 8 TCP and 5 UDP ports over IPv4 and IPv6. "Without the package" is the same system before installation.

## Three levels, a public network

| What | Without the package | Standard | Strict | Maximum |
|---|---|---|---|---|
| Names of six sites | 48–86 ms | 25–84 ms | 26–164 ms, one name 1.3 s | 30–142 ms |
| 40 names with pauses, no cache: half, nine out of ten, worst | 10, 51, 64 ms | 10, 66, 184 ms | 17, 105, 207 ms | like strict, not measured |
| Plain DNS from the PC per connection | 16 requests, all names visible | 3, all `ping.archlinux.org` | 0 | 0 |
| What Quad9 says about the method | another DNS | `dot` | `dot` | `dot` |
| PC name over Wi-Fi: DHCP, mDNS, LLMNR | 34 packets, the router wrote it down | 0 | 0 | 0 |
| PC name over cable | not measured | yes, only in DHCP | 0 | 0 |
| Wi-Fi address, three connections | the factory one | one per network, the same every time | the same every time, a different one after a restart | three different ones |
| Open TCP ports from the same network, all 65535 | 10 | 1: ssh | 1: ssh | 1: ssh |
| The same over IPv6, 9 ports | 9 | 1: ssh | 1: ssh | 1: ssh |
| UDP replies, 5 ports | 5 | 0 | 0 | 0 |
| Knocking from the host on forwarded 8000, 27036, 53317 | 3 open | 0 | 0 | 0 |
| "To everyone on the network" broadcasts, 6 kinds: Steam, KDE Connect, LocalSend, SSDP, mDNS over IPv4 and IPv6 | all go out | 0 | 0 | 0 |
| A call (STUN), stores and Discord over 443 | 2 of 2, 5 of 5 | the same | the same | the same |
| Steam sign-in servers | 4 of 21 | 4 of 21 | 4 of 21 | 4 of 21 |

ssh is open because the test image had it enabled before the package was installed. Without it there are no open ports.

## At home

| What | Standard | Strict | Maximum |
|---|---|---|---|
| "To everyone on the network" broadcasts | go out | go out | go out |
| The printer is found by itself | yes | yes | no |
| Printing by address | yes | yes | yes |
| Names from the home router (`nas.lan`) | yes | yes | yes |
| LocalSend allowed, knocking from the host | only 53317 | not measured | not measured |

Of the test ports, `allow` opens at home: steam TCP 27036, 27040 and UDP 27031; localsend 53317; kdeconnect 1716; airplay UDP 6001; chromecast TCP 8010. After "Public" the ports are closed, after "Home" they are open again.

## Traces on disk, and apps

| What | Without the measure | With the measure |
|---|---|---|
| A program crashed | its memory is saved to disk | only a line about the crash is saved |
| A Flatpak app with access to the whole home folder reads an SSH key | reads it | does not see the file, sees an ordinary note |
| IPv6 address to the outside | permanent | temporary |
| Journal entries older than a month, VM clock 35 days ahead | not checked | deleted |
| Thumbnails | stay | still there on day 29, deleted on day 31 |
| Firefox: `toolkit.telemetry.unified`, `app.normandy.enabled` | true | false |
| Firefox: HTTPS only | no | yes, at the maximum level |
| `DO_NOT_TRACK` for apps and the terminal | no | yes |

## Scenarios

| Case | Outcome |
|---|---|
| Port 853 silently closed, standard | names after 8.4 s, in the open from Quad9 |
| The same with 0.2.1 | in the open from Quad9, a notification says there is no encryption. Only `check-dns`, not repeated in the machine |
| Port 853 closed, port 53 intercepted or faked; a stranger's certificate on 853 | before 0.2.1 the fake passed for Quad9. Now the network's DNS is used and a notification appears. Only `check-dns` |
| The same, strict | after 16 s the network's DNS is used and a notification appears. The port was opened: Quad9 came back after 118 s |
| The same, strict and `dns-hard` | 40 s without names, 0 plain requests |
| Clock reset to 2019, name cache empty, strict | after 4 s the network's DNS is used, after 36 s the time is right and Quad9 is back |
| A hotel with a sign-in page, strict | `net login` opens the page, the rest of the system stays on Quad9, the temporary profile is deleted |
| WireGuard for all traffic, three levels | 0 DNS requests past the tunnel, internal names are found |
| The PC shares its internet; a virtual machine behind `virbr0` | address, names and a site work |
| Another router on the same cable | the network counts as public, the question is asked again |
| A new Wi-Fi from the session | no administrator password needed, the question is asked |

## Installing and undoing

- **On a running system:** `pacman -U` took 4–8 s, no restart needed. Questions about networks and notifications begin with the next sign-in.
- **From the installer (`arch-chroot`):** the live system is untouched, the first boot has no failed services, the level is the chosen one.
- **`undo`:** all 29 measures and 5 services were flipped, and 276 lines changed in a snapshot of files, services, DNS, kernel and firewall. After `undo` there are no differences, 2.6 s. The "Home" and "Public" answers stay.
- **Things turned off outside the program** (`ufw disable`, a stopped chrony): an update and other switches leave them alone. `undo`, choosing a level and turning on the measure itself repair them.
- **`pacman -R`:** files, services, DNS and NetworkManager are as before installation. Until a restart, the bans on kexec and ICMP redirect and empty ufw chains remain. ufw and chrony themselves stay turned off.
- **Boot to the sign-in screen:** median 0.78 s without the package (18 runs), 0.87 s with it (20). The host was busy, the difference is within the noise. Two boots with the package took 4 s while another VM was starting next to them; it did not happen again in 10 more runs.

## Screen and permissions

- The question "Is this your home network?" shows with its buttons, and "Home" works without a password. An unanswered question stays in the notification center.
- Settings asks for the password once for several changes. Esc gives `cancelled`, another user `denied`.
- Hyprland permission rules, drawing on the host's graphics card: `grim` and the overview thumbnails work. An unknown program waits for an answer in a translated window, and after "Deny" gets an empty picture.

## New in 0.2.0 (28 December 2026, virtual machine)

- **Update from 0.1.0**: the earlier measures are in place, the new measures of the level turn on by themselves. Levels and `undo` switch in 0.7–1.4 s, and "not working" is empty at strict and maximum.
- **Tor for the whole PC**: check.torproject.org answers `IsTor: true`, ping and UDP do not get out, names and IPv6 go through Tor. Tor killed: the network is closed. A restart was recorded from outside the machine: before Tor started, only DHCP and IPv6 service packets went out. A site opened in 0.7–0.9 s.
- **Only through a VPN**: a WireGuard tunnel from NetworkManager. Without it TCP, UDP, ping and plain DNS are closed, and even root could not download a package. The tunnel is up but the server is gone: closed. Only encrypted requests to Quad9 on port 853 went past the tunnel.
- **Ads and trackers**, measured with the list of versions before 0.3.0, 85,523 names (now 114,972 from other sources, not measured again): a block takes 1.5 ms including the start of `resolvectl`. `systemd-resolved` takes 10–21 MB instead of 7. The same list through `static.d/*.rr` would cost 100 MB. Exceptions and edits of `/etc/hosts` are picked up on the fly.
- **Your own DNS server**: it answers at home, Quad9 on a public network. The server went silent: 7 s after the check (which runs every two minutes) Quad9 answers; it came back: the server again. A wrong address is not accepted.
- **USB while locked**: on the real lock screen of the shell a new device is blocked, so is a strange one in the keyboard's port, and the keyboard itself comes back. After the password everything connected by itself.
- **Browsers**: 33 setting names exist in Firefox 162, all values were accepted. A page sees UTC time and a rounded screen size, location is closed; after a normal close there are no cookies and no history. Helium: location, sensors, fonts and idle detection are closed, nothing is left after exit.
- **The microphone** disappears from PipeWire and comes back, **the camera driver** is not loaded, the journal on disk disappears, the common Flatpak ban is added next to the existing one.
- **Removing the package** with Tor, VPN, USB and blocking turned on: no rules, services or links left in `/etc`, the network works.

## Not checked

- A real camera, a Bluetooth headset, laptop sleep with the USB lock, a real Pi-hole, the Mullvad app and OpenVPN in the "only through a VPN" mode.
- Real Wi-Fi and Bluetooth cards, sleep and wake, NVIDIA, games and anti-cheats.
- Signing in to Steam and Discord, a conversation, streaming to a TV, a real printer, a phone, speakers, Chromecast.
- Helium: the HTTPS and ECH rules are in place, but were not seen in the browser itself. The same for `bluetooth`.
- A provider that blocks port 853, and a real hotel: only imitations of them.
- IPv6 from a provider: the test setup only had the home address `fd66::`.
- Waydroid: there is a rule for it, but it was not started.
- A week of journal at strict: the same setting with another period, not looked at separately.

## Weak spots

- Tor hides the address, not the person: a site recognizes them by the account they sign in to and by the browser. The PC sets its clock past Tor, otherwise Tor cannot connect.
- The ad list does not touch ads that a site serves from its own address, for example on YouTube. A new list comes with a package update.
- The USB lock recognizes a device by its name, number and port. They can be faked by someone who knows them in advance.
- If the browser is killed rather than closed, the cleanup does not happen at that moment.
- At the standard level NetworkManager asks the network for the name `ping.archlinux.org` every five minutes: it gives away Arch. Without it the hotel sign-in does not pop up.
- At strict, two names over all runs took 1.3 and 3.6 s. It looks like a lost packet, the cause was not found; 48 names right after eight connections fit into 47 ms.
- Docker containers ask for names in the open, and their published ports are visible to the network past ufw.
- The Flatpak ban applies to apps installed for all users, as the store installs them. It does not affect apps installed with `--user`.
- At maximum the router gives out a new address every time: connecting takes 2–3 s longer.
- The PC answers ping.

## The DNS watchdog without a machine

`pkgs/apogee-privacy/check-dns`: 22 fake and real networks, half a minute, no root. On 31 December 2026 all of them passed; the earlier program (0.2.0) took every fake for Quad9. The real systemd-resolved is replaced there, so after changes to the watchdog, close port 853 once in a machine too.
