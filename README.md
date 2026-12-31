# Apogee packages

The update repository of [Apogee](https://github.com/babyycoded), an Arch Linux based distribution. The system downloads packages from here by itself; there is nothing to fetch by hand.

- **Packages** are in the [`packages`](../../releases/tag/packages) release, the pacman databases in the [latest release](../../releases/latest).
- **Signatures.** Packages and databases are signed with the key `3CE2C7785876FC3F68EEDF40313EC783512C16ED`. Its public part comes with the system, in the `apogee-keyring` package.
- **Sources.** The `recipes` directory holds build recipes and patches for the packages based on other people's code: the kernel, the CPU scheduler, the terminal, the animation plugin, the boot hooks, the list of blocked hosts and the file manager extension. Each `PKGBUILD` lists the source address, checksums and license.
- **Contact:** apogee.os@proton.me
