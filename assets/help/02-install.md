<!-- Start | download | Install VectraOS | installation setup usb stick update encryption partition disk remove uninstall windows -->
# Install VectraOS

You need a computer with a 64-bit processor from Intel or AMD, 512 MB of memory and 4 GB of space. The space can also be a USB stick: VectraOS then travels with you.

**The installer uses a whole disk and deletes everything on it.** It cannot share a disk with Windows or another system. Copy your files somewhere else first.

## Step by step

1. Open the [installer](run:installer). It is also on the desktop of a system started from a stick or disc.
2. Choose language of the keyboard and time zone.
3. Choose the disk. Look at its name and size twice.
4. Choose whether to **encrypt** the disk. You then type a passphrase at every start. Without it nobody can read your files, and nobody can bring them back, not even you.
5. Choose whether to copy the [full programming languages](programming.md). They need about 700 MB. You can add them later.
6. Enter your name and a password, look at the summary, and start.

It takes a few minutes. Restart afterwards and take out the stick.

## If the computer does not start from the stick

- Open the boot menu of the computer. The key is often F12, F11, F10, F8 or Esc, pressed right after switching on.
- **Secure Boot** has to be off. It is a setting of the firmware (BIOS or UEFI). VectraOS is not signed by Microsoft.
- Write the image again. In VectraOS the app [Disks](run:disks) does that: open the image, then choose “Write to a drive”.

## Update

Start from a newer stick and open the installer. When it finds a VectraOS on the disk it offers **Update**. Your accounts, files and settings stay.

## Remove VectraOS

Install another system over it. Its installer can use the whole disk again.
