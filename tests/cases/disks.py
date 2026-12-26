# SPDX-License-Identifier: GPL-3.0-or-later
"""Disks: what the app asks the system service to do. The drives are invented, the requests go into a file."""

LIST = """sda|Samsung SSD|0|500107|||0|0|||
sda2|Samsung SSD|2|134|sda|VECTRABOOT|0|0|vfat||esp
sda3|Samsung SSD|136|499900|sda|VectraOS|0|0|vecfs|/|root
sdb|SanDisk Ultra|0|61530|||1|0|||
sdb1|SanDisk Ultra|1.05|20000|sdb|PHOTOS|1|0|vfat|/run/media/PHOTOS|
sdb2|SanDisk Ultra|20001.05|16000|sdb||1|0|veccrypt||
sdb3|SanDisk Ultra|36001.05|9000|sdb|Projects|1|0|vecfs||
sdc|Second disk|0|250000|||0|0|||
sdc1|Second disk|1.05|249000|sdc|old|0|0|ntfs||
sdd|Tiny|0|30|||1|0|||
"""


def disks(name, args, script, want, more=None, env=None, said=None, files=None):
    """want: the requests, in order"""

    def check(home, out):
        p = home / "vsys.log"
        got = [x.replace(str(home), "~") for x in p.read_text().splitlines()] if p.exists() else []
        return None if got == want else f"asked for {got}\n{out[-600:]}"

    case(
        "disks: " + name,
        "disks",
        args,
        "wait 0.3\n" + script + "\nwait 0.4",
        {"list": LIST, "big.iso": b"\0" * 50_000_000 if "write" in name else b"x" * 4096, **(files or {})},
        size="860x580",
        check=check,
        said=said,
        env=dict(AURA_DISKS="list", VSYS_LOG="vsys.log", **(env or {})),
    )


MENU1, MENU2, MENU3 = (
    "click 806 217\nwait 0.2",
    "click 806 283\nwait 0.2",
    "click 806 349\nwait 0.2",
)  # the three partitions of the stick
disks(
    "a new partition",
    ["/dev/sdb"],
    "click 757 414\nwait 0.2\ntype Backup\nkey enter",
    ["disk-add\tsdb\t45001736192\t16527654912\tvecfs\tBackup\t"],
)
disks(
    "a new partition for all computers",
    ["/dev/sdb"],
    "click 757 414\nwait 0.2\ntype Backup\nclick 430 325\nkey enter",
    ["disk-add\tsdb\t45001736192\t16527654912\tvfat\tBackup\t"],
)
disks(
    "nothing without a yes",
    ["/dev/sdb"],
    "click 757 414\nwait 0.2\ntype Backup\nkey esc\nwait 0.2\n" + MENU3 + "\nclick 711 507\nwait 0.2\nkey esc",
    [],
)
disks(
    "erase a partition",
    ["/dev/sdb"],
    MENU3 + "\nclick 711 408\nwait 0.2\nkey ctrl+a\ntype New name\nkey enter",
    ["disk-format\tsdb3\tvecfs\tNew name\t"],
)
disks(
    "erase and encrypt",
    ["/dev/sdb"],
    MENU3
    + "\nclick 711 408\nwait 0.2\nkey tab\nkey space\nkey tab\ntype correct horse\nkey tab\ntype correct horse\nkey enter",
    ["disk-format\tsdb3\tvecfs\tProjects\tcorrect horse"],
)
disks(
    "two different passphrases do nothing",
    ["/dev/sdb"],
    MENU3
    + "\nclick 711 408\nwait 0.2\nkey tab\nkey space\nkey tab\ntype correct horse\nkey tab\ntype correct house\nkey enter",
    [],
)
disks(
    "a short passphrase does nothing",
    ["/dev/sdb"],
    MENU3 + "\nclick 711 408\nwait 0.2\nkey tab\nkey space\nkey tab\ntype short\nkey tab\ntype short\nkey enter",
    [],
)
disks("delete a partition", ["/dev/sdb"], MENU3 + "\nclick 711 507\nwait 0.2\nkey enter", ["disk-delete\tsdb\t3"])
disks("check a partition", ["/dev/sdb"], MENU3 + "\nclick 711 438\nwait 0.4", ["disk-check\tsdb3\t0"])
disks(
    "repair what the check found",
    ["/dev/sdb"],
    MENU3 + "\nclick 711 438\nwait 0.6\nkey enter",
    ["disk-check\tsdb3\t0"],
    env=dict(AURA_JOB="job"),
    files={"job": "P 0.1 Checking\nT inode 5 is damaged\nDONE Damage was found\n"},
)
disks("nothing that is open can be erased", ["/dev/sdb"], MENU1 + "\nclick 711 276\nwait 0.2\nkey enter", [])
disks("eject", ["/dev/sdb"], "click 800 80", ["unmount\tsdb1"])
disks(
    "unlock",
    ["/dev/sdb"],
    "click 733 283\nwait 0.2\ntype open sesame\nkey enter",
    ["unlock\tsdb2\topen sesame"],
    env=dict(VSYS_ANSWER="/run/media/Secret"),
    said=["launch: files '/run/media/Secret'"],
)
disks(
    "unlock from the command line",
    ["--unlock", "/dev/sdb2"],
    "type open sesame\nkey enter",
    ["unlock\tsdb2\topen sesame"],
    env=dict(VSYS_ANSWER="/run/media/Secret"),
    said=["launch: files '/run/media/Secret'"],
)
disks(
    "a wrong passphrase can be typed again",
    ["--unlock", "sdb2"],
    "type one\nkey enter\nwait 0.2\ntype two\nkey enter",
    ["unlock\tsdb2\tone", "unlock\tsdb2\tonetwo"],
    env=dict(VSYS_ERROR="This passphrase is not right."),
)
disks(
    "change the passphrase",
    ["/dev/sdb"],
    MENU2 + "\nclick 711 403\nwait 0.2\ntype old one 1\nkey tab\ntype new one 12\nkey tab\ntype new one 12\nkey enter",
    ["cryptchange\tsdb2\told one 1\tnew one 12"],
)
disks(
    "open a drive",
    ["/dev/sdb"],
    "click 865 349\nclick 865 349\nclick 740 349",
    ["mount\tsdb3"],
    env=dict(VSYS_ANSWER="/run/media/Projects"),
    said=["launch: files '/run/media/Projects'"],
)
disks(
    "look into an image",
    ["big.iso"],
    "click 430 270",
    ["attach\t~/big.iso"],
    env=dict(VSYS_ANSWER="/run/media/X"),
    said=["launch: files '/run/media/X'"],
)
disks(
    "write an image",
    ["big.iso"],
    "click 430 330\nwait 0.3\nclick 430 280\nwait 0.2\nkey enter",
    ["unmount\tsdb1", "disk-write\tsdb\t~/big.iso"],
)
disks(
    "write an image: the drive is too small",
    ["big.iso"],
    "click 430 330\nwait 0.3\nclick 430 340\nwait 0.2\nkey enter",
    [],
)
disks("write an image: a drive has to be chosen", ["big.iso"], "click 430 330\nwait 0.3\nkey enter", [])
disks(
    "the drive of the system is left alone",
    ["/dev/sda"],
    "click 806 217\nwait 0.2\nkey down\nkey enter\nclick 757 349\nwait 0.2\ntype x\nkey enter\nclick 700 80\nwait 0.1\nkey enter",
    [],
)
disks("a built-in drive needs a second yes", ["/dev/sdc"], "click 800 80\nwait 0.2\ntype Data\nkey enter", [])
disks(
    "a built-in drive after the second yes",
    ["/dev/sdc"],
    "click 800 80\nwait 0.2\ntype Data\nkey tab\nkey tab\nkey space\nwait 0.1\nclick 600 450",
    ["disk-format\tsdc\tvecfs\tData\t"],
)
