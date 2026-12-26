<!-- System | help | When something goes wrong | problem error crash black screen no sound no internet slow frozen start boot menu repair memory full -->
# When something goes wrong

## A program does not react

Press **Ctrl + Shift + Esc** for the [System Monitor](run:monitor), choose the program and click “End”. Super + Q closes the window in front.

## VectraOS does not start

Switch the computer on and hold the **space bar**. A menu appears:

- **VectraOS, showing messages** shows what happens during the start. The last lines tell where it stops.
- **VectraOS, text mode for repairs** starts a command line instead of the desktop.
- **VectraOS without the disk** starts like from a stick. You can reach your files and save them.

## The picture is too large, too small or in the wrong resolution

The resolution comes from the firmware. After installing you can choose another one in [Display](run:settings%20display). The size of texts and buttons is there as well.

## No internet

1. Is the cable or the phone listed under [Network](run:settings%20network)?
2. Pull it out and plug it in again.
3. On a phone, USB tethering has to be switched on again after every connection.

There is no [Wi-Fi](internet.md).

## No sound

Look at the slider behind the symbols at the top right, then at [Sound](run:settings%20sound). Try headphones: on some laptops only one of the two works.

## Memory runs out

Close apps you do not need. The [System Monitor](run:monitor) sorts them by memory. For programming, use the [light languages](programming.md).

## A stick is not read

VectraOS reads FAT and VecFS, but not NTFS or exFAT. [Disks](run:disks) shows what is on it and can check it for damage.
