<!-- System | disk | Disks and encryption | partition format erase usb stick iso image write encrypt passphrase vecfs fat check repair -->
# Disks and encryption

[Disks](run:disks) shows every drive and what is on it. It cannot change the disk VectraOS runs from.

## Erase or format a stick

Choose the drive, then “Erase”. There are two kinds:

- **For all computers** (FAT): also works in Windows, macOS, cameras and televisions. Single files can have up to 4 GB.
- **For VectraOS** (VecFS): safe against power cuts, saves space by compressing, and can be encrypted.

## Encrypt a drive

Choose “For VectraOS” and switch on “Encrypt it with a passphrase”. When you plug the drive in later, VectraOS asks for the passphrase. Other systems cannot open it. VectraOS uses AES-256-XTS, and Argon2id makes guessing slow.

## Disk images

Open an `iso` or `img` file in [Disks](run:disks) to look inside, or to **write it to a stick** from which a computer can start. Afterwards everything is read back and compared.

## Check a drive

If a stick was pulled out too early, choose “Check for damage” in the menu of the partition. It can repair what it finds.

## When the disk is full

[Vectra Cleaner](run:cleaner) shows what takes the space: caches, the trash, large files and files that exist twice.
