#!/usr/bin/env python3
"""
Build a reproducible, read-only-by-intent FAT32 test image for the ESP32-P4
bring-up.  No root privileges and no external tools: everything from the MBR
to the directory entries is written here, which is also what makes the output
byte-reproducible.  mtools is not present on every host, and newfs_msdos
stamps a volume ID from the clock.

Layout is deliberately the same shape as the D1001 test card, so the A2
discovery path sees what it already knows how to read: one MBR partition of
type 0x0b starting at LBA 2048.

Nondeterminism is eliminated rather than documented away.  There is exactly
one field that a normal formatter randomises, the volume serial, and it is
fixed by --serial.  File timestamps are fixed by --timestamp.  Given the same
inputs and the same two options, the output is identical byte for byte.
"""

import argparse
import hashlib
import os
import struct
import sys

SECTOR = 512
# MBR sector addresses are 32-bit, so the last addressable LBA is 2^32 - 1.
MAX_IMAGE_SECTORS = 0x100000000


def parse_size_bytes(value):
    """Parse a positive, sector-aligned image size in bytes."""
    try:
        size = int(value, 0)
    except ValueError as exc:
        raise argparse.ArgumentTypeError(
            "must be an integer byte count") from exc
    if size <= 0:
        raise argparse.ArgumentTypeError("must be positive")
    if size % SECTOR:
        raise argparse.ArgumentTypeError(
            "must be a multiple of %d bytes" % SECTOR)
    if size // SECTOR > MAX_IMAGE_SECTORS:
        raise argparse.ArgumentTypeError(
            "exceeds the MBR addressable image size")
    return size


def lfn_checksum(short_name: bytes) -> int:
    s = 0
    for b in short_name:
        s = (((s & 1) << 7) | (s >> 1)) + b
        s &= 0xFF
    return s


class Entry:
    """One file or directory to place in the image."""

    def __init__(self, name, is_dir=False, data=b"", children=None):
        self.name = name
        self.is_dir = is_dir
        self.data = data
        self.children = children or []
        self.cluster = 0


class FatImage:
    """FAT32 or FAT16, in one place because they differ in less than they share.

    What actually differs: the width of a FAT entry, where the root directory
    lives, how many reserved sectors precede the FATs, and the layout of the
    boot sector's second half.  Everything above that - the MBR, short and
    long names, directory entries, cluster chains - is identical, so it is
    written once.

    FAT16 exists here because the ESP32-P4's flash cannot hold a FAT32
    volume at all: FAT32 is only FAT32 above 65524 clusters, which is 33.5 MB
    at 512-byte clusters, and the whole flash is 32 MB.
    """

    def __init__(self, total_sectors, part_start, sectors_per_cluster,
                 serial, timestamp, label, fat_bits=32, writable=False):
        self.total_sectors = total_sectors
        # Files are marked read-only (ATTR_READ_ONLY) unless the volume is
        # meant to be written on the board, as the ENVARC: one is
        self.file_attr = 0x00 if writable else 0x01
        self.part_start = part_start
        self.spc = sectors_per_cluster
        self.serial = serial
        self.timestamp = timestamp
        self.label = label
        self.fat_bits = fat_bits

        if fat_bits not in (12, 16, 32):
            raise SystemExit("fat_bits must be 12, 16 or 32")

        self.part_sectors = total_sectors - part_start
        self.num_fats = 2

        if fat_bits == 32:
            # The FSInfo sector, the backup boot sector at 6 and its FSInfo
            # all live in the reserved area, and 32 is what every formatter
            # leaves for them.
            self.reserved = 32
            self.root_entries = 0
            self.entry_bytes = 4
            self.eoc = 0x0FFFFFFF
            self.media_fat0 = 0x0FFFFFF8
        elif fat_bits == 16:
            # FAT16 has no FSInfo and no backup boot sector, so one reserved
            # sector is the boot sector itself.  512 root entries is the
            # conventional choice and fills exactly 32 sectors.
            self.reserved = 1
            self.root_entries = 512
            self.entry_bytes = 2
            self.eoc = 0xFFFF
            self.media_fat0 = 0xFFF8
        else:
            # FAT12, for a volume too small for FAT16's 4085 clusters: laid
            # out like FAT16 (fixed root directory, one reserved sector),
            # with entries packed one and a half bytes each.  128 root
            # entries are 8 sectors, plenty for a settings volume.
            self.reserved = 1
            self.root_entries = 128
            self.entry_bytes = 1.5
            self.eoc = 0xFFF
            self.media_fat0 = 0xFF8

        self.root_sectors = (self.root_entries * 32 + SECTOR - 1) // SECTOR

        # Solve for the FAT size: every cluster needs entry_bytes in each FAT.
        # Iterate because the cluster count depends on the FAT size and back.
        fat_sectors = 1
        while True:
            data_sectors = self.part_sectors - self.reserved \
                - self.root_sectors - self.num_fats * fat_sectors
            clusters = data_sectors // self.spc
            needed = int((int((clusters + 2) * self.entry_bytes + 0.5)
                          + SECTOR - 1) // SECTOR)
            if needed <= fat_sectors:
                break
            fat_sectors = needed
        self.fat_sectors = fat_sectors
        self.data_start = (self.reserved + self.num_fats * self.fat_sectors
                           + self.root_sectors)
        self.clusters = (self.part_sectors - self.data_start) // self.spc

        # Refuse to emit something that calls itself one type and is another.
        # These thresholds are in the specification, hosts enforce them, and
        # so does AROS's own handler when it decides which FAT it is looking
        # at.
        if fat_bits == 32 and self.clusters < 65525:
            raise SystemExit(
                "only %d clusters: FAT32 requires at least 65525.  Use a "
                "larger --size-mb/--size-bytes or a smaller "
                "--cluster-sectors."
                % self.clusters)
        if fat_bits == 12 and self.clusters >= 4085:
            raise SystemExit(
                "%d clusters: FAT12 allows at most 4084.  Use FAT16 or a "
                "smaller volume." % self.clusters)
        if fat_bits == 16 and not (4085 <= self.clusters <= 65524):
            raise SystemExit(
                "%d clusters: FAT16 requires 4085 to 65524.  Adjust "
                "--size-mb/--size-bytes or --cluster-sectors."
                % self.clusters)

        # Cluster 0 and 1 are reserved.  On FAT32 cluster 2 is the root
        # directory; on FAT16 the root is not a cluster at all and 2 is the
        # first thing allocated.
        self.fat = [0] * (self.clusters + 2)
        self.fat[0] = self.media_fat0
        self.fat[1] = self.eoc
        self.next_free = 2
        self.cluster_data = {}
        self.root_raw = b""

    def alloc_chain(self, nbytes):
        """Allocate a cluster chain for nbytes and return its first cluster."""
        size = self.spc * SECTOR
        n = max(1, (nbytes + size - 1) // size)
        first = self.next_free
        for i in range(n):
            c = self.next_free
            self.next_free += 1
            if self.next_free > self.clusters + 2:
                raise SystemExit("image too small for its contents")
            self.fat[c] = self.eoc if i == n - 1 else c + 1
        return first, n

    def write_chain(self, first, data):
        size = self.spc * SECTOR
        c = first
        off = 0
        while off < len(data) or off == 0:
            chunk = data[off:off + size]
            self.cluster_data[c] = chunk.ljust(size, b"\0")
            off += size
            if off >= len(data):
                break
            c = self.fat[c]
        return

    # ---- directory entries -------------------------------------------------

    def _short_name(self, name, used):
        base, _, ext = name.partition(".")
        base = "".join(ch for ch in base.upper()
                       if ch.isalnum() or ch in "-_")[:8] or "FILE"
        ext = "".join(ch for ch in ext.upper() if ch.isalnum())[:3]
        cand = base.ljust(8)[:8] + ext.ljust(3)[:3]
        if cand in used:
            for n in range(1, 1000):
                tail = "~%d" % n
                cand = (base[:8 - len(tail)] + tail).ljust(8)[:8] \
                    + ext.ljust(3)[:3]
                if cand not in used:
                    break
        used.add(cand)
        return cand.encode("ascii")

    def _needs_lfn(self, name, short):
        base, _, ext = name.partition(".")
        return not (name.upper() == name
                    and len(base) <= 8 and len(ext) <= 3
                    and short.decode("ascii") ==
                    (base.upper().ljust(8) + ext.upper().ljust(3)))

    def dir_entry(self, name, short, attr, cluster, size, used):
        out = b""
        if self._needs_lfn(name, short):
            chk = lfn_checksum(short)
            units = name.encode("utf-16-le")
            units += b"\x00\x00"
            per = 26
            chunks = [units[i:i + per] for i in range(0, len(units), per)]
            for idx in range(len(chunks) - 1, -1, -1):
                part = chunks[idx].ljust(per, b"\xff")
                seq = idx + 1
                if idx == len(chunks) - 1:
                    seq |= 0x40
                out += bytes([seq]) + part[0:10] + b"\x0f\x00" \
                    + bytes([chk]) + part[10:22] + b"\x00\x00" + part[22:26]
        # Built field by field rather than with one struct format string: the
        # FAT32 cluster number is split across offsets 20 and 26, which no
        # single format can express in the right order.
        date, time = self.timestamp
        e = bytearray(32)
        e[0:11] = short
        e[11] = attr
        struct.pack_into("<H", e, 14, time)     # creation time
        struct.pack_into("<H", e, 16, date)     # creation date
        struct.pack_into("<H", e, 18, date)     # last access date
        struct.pack_into("<H", e, 20, (cluster >> 16) & 0xFFFF)
        struct.pack_into("<H", e, 22, time)     # write time
        struct.pack_into("<H", e, 24, date)     # write date
        struct.pack_into("<H", e, 26, cluster & 0xFFFF)
        struct.pack_into("<I", e, 28, size)
        return out + bytes(e)

    def build_dir(self, entries, self_cluster, parent_cluster, is_root):
        """Lay out one directory and recurse.  Returns its raw bytes."""
        used = set()
        raw = b""
        if is_root:
            # The volume label, as a directory entry with the volume-id
            # attribute.  BS_VolLab in the VBR is not enough: it is a legacy
            # copy, and a filesystem that wants the name reads this entry
            # instead.  AROS's FAT handler does exactly that, and without it
            # it named the volume from its serial number (0x00D1505A appeared
            # as `00D1-505A` on the board on 2026-08-23).  Written first, and
            # before any file, because that is where every tool that writes
            # one puts it.
            date, time = self.timestamp
            e = bytearray(32)
            e[0:11] = self.label.ljust(11)[:11].encode("ascii").upper()
            e[11] = 0x08                        # ATTR_VOLUME_ID
            struct.pack_into("<H", e, 14, time)
            struct.pack_into("<H", e, 16, date)
            struct.pack_into("<H", e, 18, date)
            struct.pack_into("<H", e, 22, time)
            struct.pack_into("<H", e, 24, date)
            raw += bytes(e)
            # Reserve the name so a file called AROSP4TEST cannot collide
            # with it in the 8.3 namespace.
            used.add(bytes(e[0:11]))
        else:
            date, time = self.timestamp
            # The specification requires `..` to be zero when the parent is
            # the root directory, not the root's own cluster number.  fsck
            # flags the difference, correctly.  On FAT16 the root has no
            # cluster number at all and is carried as 0 already.
            root_cl = 2 if self.fat_bits == 32 else 0
            up = 0 if parent_cluster == root_cl else parent_cluster
            for nm, cl in ((b".          ", self_cluster),
                           (b"..         ", up)):
                e = bytearray(32)
                e[0:11] = nm
                e[11] = 0x10
                struct.pack_into("<H", e, 14, time)
                struct.pack_into("<H", e, 16, date)
                struct.pack_into("<H", e, 18, date)
                struct.pack_into("<H", e, 20, (cl >> 16) & 0xFFFF)
                struct.pack_into("<H", e, 22, time)
                struct.pack_into("<H", e, 24, date)
                struct.pack_into("<H", e, 26, cl & 0xFFFF)
                raw += bytes(e)

        for ent in entries:
            short = self._short_name(ent.name, used)
            if ent.is_dir:
                first, _ = self.alloc_chain(self.spc * SECTOR)
                ent.cluster = first
                raw += self.dir_entry(ent.name, short, 0x10, first, 0, used)
            else:
                if len(ent.data) == 0:
                    ent.cluster = 0
                    raw += self.dir_entry(ent.name, short, self.file_attr,
                                          0, 0, used)
                else:
                    first, _ = self.alloc_chain(len(ent.data))
                    ent.cluster = first
                    self.write_chain(first, ent.data)
                    raw += self.dir_entry(ent.name, short, self.file_attr,
                                          first, len(ent.data), used)
        return raw

    def place_tree(self, tree):
        """Place the root directory and everything under it.

        On FAT32 the root is cluster 2 like any other directory.  On FAT16 it
        is a fixed area between the FATs and the data, so it gets no cluster
        and its bytes are kept aside for render() to place.
        """
        if self.fat_bits == 32:
            first, _ = self.alloc_chain(self.spc * SECTOR)
            assert first == 2, "root directory must be cluster 2"
            root_cl = 2
        else:
            root_cl = 0

        pending = [(tree, root_cl, 0, True)]
        while pending:
            entries, self_cl, parent_cl, is_root = pending.pop(0)
            raw = self.build_dir(entries, self_cl, parent_cl, is_root)

            if is_root and self.fat_bits != 32:
                limit = self.root_entries * 32
                if len(raw) > limit:
                    raise SystemExit(
                        "root directory needs %d bytes but FAT12/16 reserves "
                        "%d: raise the root entry count" % (len(raw), limit))
                self.root_raw = raw.ljust(limit, b"\0")
            else:
                size = self.spc * SECTOR
                if len(raw) > size:
                    # Every directory receives one cluster when its parent
                    # is built.  Extend that existing chain here once the
                    # complete set of short and long-name entries tells us
                    # its real size.  Directory clusters need not be
                    # contiguous; write_chain() follows the FAT just like a
                    # reader does.
                    extra, _ = self.alloc_chain(len(raw) - size)
                    if self.fat[self_cl] != self.eoc:
                        raise SystemExit("directory chain already extended")
                    self.fat[self_cl] = extra
                self.write_chain(self_cl, raw)

            for ent in entries:
                if ent.is_dir:
                    pending.append((ent.children, ent.cluster, self_cl, False))

    # ---- on-disk structures ------------------------------------------------

    def part_type(self):
        """The MBR type byte.  partition.library maps this to a DosType, and
        rom/partition/partition_types.c is the table that decides: 0x0b gives
        FAT\\2 and 0x0e gives FAT\\1, which are the two the FAT handler
        registers for FAT32 and FAT16."""
        if self.fat_bits == 12:
            return 0x01
        return 0x0B if self.fat_bits == 32 else 0x0E

    def mbr(self):
        b = bytearray(SECTOR)
        off = 446
        b[off] = 0x00                      # not bootable, nothing reads it
        b[off + 4] = self.part_type()
        struct.pack_into("<I", b, off + 8, self.part_start)
        struct.pack_into("<I", b, off + 12, self.part_sectors)
        b[510] = 0x55
        b[511] = 0xAA
        return bytes(b)

    def vbr(self):
        """The boot sector.  Everything up to offset 36 is common; after that
        FAT32 has its own fields and pushes the extended boot record to 64,
        while FAT16 puts that record at 36."""
        b = bytearray(SECTOR)
        b[0:3] = b"\xeb\x58\x90" if self.fat_bits == 32 else b"\xeb\x3c\x90"
        b[3:11] = b"AROSP4  "
        struct.pack_into("<H", b, 11, SECTOR)
        b[13] = self.spc
        struct.pack_into("<H", b, 14, self.reserved)
        b[16] = self.num_fats
        struct.pack_into("<H", b, 17, self.root_entries)
        struct.pack_into("<H", b, 19, 0)       # small total, 0 when > 65535
        b[21] = 0xF8
        struct.pack_into("<H", b, 22,
                         0 if self.fat_bits == 32 else self.fat_sectors)
        struct.pack_into("<H", b, 24, 63)
        struct.pack_into("<H", b, 26, 255)
        struct.pack_into("<I", b, 28, self.part_start)
        struct.pack_into("<I", b, 32, self.part_sectors)

        if self.fat_bits == 32:
            struct.pack_into("<I", b, 36, self.fat_sectors)
            struct.pack_into("<H", b, 40, 0)   # flags
            struct.pack_into("<H", b, 42, 0)   # version
            struct.pack_into("<I", b, 44, 2)   # root cluster
            struct.pack_into("<H", b, 48, 1)   # FSInfo sector
            struct.pack_into("<H", b, 50, 6)   # backup VBR sector
            ebr = 64
            fstype = b"FAT32   "
        else:
            ebr = 36
            fstype = b"FAT12   " if self.fat_bits == 12 else b"FAT16   "

        b[ebr] = 0x80                          # BS_DrvNum
        b[ebr + 2] = 0x29                      # BS_BootSig
        struct.pack_into("<I", b, ebr + 3, self.serial)
        b[ebr + 7:ebr + 18] = \
            self.label.ljust(11)[:11].encode("ascii")
        b[ebr + 18:ebr + 26] = fstype
        b[510] = 0x55
        b[511] = 0xAA
        return bytes(b)

    def fsinfo(self):
        b = bytearray(SECTOR)
        b[0:4] = b"RRaA"
        b[484:488] = b"rrAa"
        free = self.clusters - (self.next_free - 2)
        struct.pack_into("<I", b, 488, free)
        struct.pack_into("<I", b, 492, self.next_free - 1)
        b[510] = 0x55
        b[511] = 0xAA
        return bytes(b)

    def render(self):
        img = bytearray(self.total_sectors * SECTOR)

        def put(lba, data):
            img[lba * SECTOR:lba * SECTOR + len(data)] = data

        put(0, self.mbr())
        p = self.part_start
        put(p, self.vbr())
        if self.fat_bits == 32:
            put(p + 1, self.fsinfo())
            put(p + 6, self.vbr())
            put(p + 7, self.fsinfo())

        fat = bytearray(self.fat_sectors * SECTOR)
        if self.fat_bits == 12:
            # Two entries share three bytes: the even one takes the low 12
            # bits, the odd one the high 12.
            for i, v in enumerate(self.fat):
                o = i * 3 // 2
                if i & 1:
                    fat[o] = (fat[o] & 0x0F) | ((v << 4) & 0xF0)
                    fat[o + 1] = (v >> 4) & 0xFF
                else:
                    fat[o] = v & 0xFF
                    fat[o + 1] = (fat[o + 1] & 0xF0) | ((v >> 8) & 0x0F)
        else:
            fmt = "<I" if self.entry_bytes == 4 else "<H"
            for i, v in enumerate(self.fat):
                struct.pack_into(fmt, fat, i * self.entry_bytes, v)
        for n in range(self.num_fats):
            put(p + self.reserved + n * self.fat_sectors, bytes(fat))

        if self.fat_bits != 32:
            put(p + self.reserved + self.num_fats * self.fat_sectors,
                self.root_raw)

        for cl, data in self.cluster_data.items():
            lba = p + self.data_start + (cl - 2) * self.spc
            put(lba, data)

        return bytes(img)


def collect(spec_dir):
    """Turn a directory on the host into the tree to place in the image."""
    def walk(path):
        out = []
        for name in sorted(os.listdir(path)):
            full = os.path.join(path, name)
            if os.path.isdir(full):
                out.append(Entry(name, True, children=walk(full)))
            else:
                with open(full, "rb") as f:
                    out.append(Entry(name, False, f.read()))
        return out
    return walk(spec_dir)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--content", required=True,
                    help="host directory whose contents become the image")
    ap.add_argument("--out", required=True)
    size_group = ap.add_mutually_exclusive_group()
    size_group.add_argument("--size-mb", type=int,
                            help="image size in MiB (default: 64)")
    size_group.add_argument("--size-bytes", type=parse_size_bytes,
                            help="exact image size in bytes; must be a "
                                 "positive multiple of 512")
    ap.add_argument("--part-start", type=int, default=2048)
    # One sector per cluster by default.  FAT32 is only FAT32 above 65524
    # clusters, and a 64 MiB image cannot reach that with larger clusters:
    # macOS refuses to mount a smaller cluster count, correctly, since the
    # specification says such a volume is FAT16.
    ap.add_argument("--cluster-sectors", type=int, default=1)
    ap.add_argument("--serial", default="0xa5051d00",
                    help="volume serial; fixed so the image is reproducible")
    ap.add_argument("--timestamp", default="2026-01-01",
                    help="date stamped on every entry, for reproducibility")
    ap.add_argument("--label", default="AROSP4TEST")
    ap.add_argument("--fat-bits", type=int, choices=(12, 16, 32), default=32,
                    help="FAT32 by default; 16 for volumes too small for it, "
                         "such as anything that has to fit in the flash")
    ap.add_argument("--writable", action="store_true",
                    help="leave files writable (no FAT read-only attribute), "
                         "for a volume that is written on the board")
    args = ap.parse_args()

    if args.size_bytes is not None:
        size_bytes = args.size_bytes
    else:
        size_mb = 64 if args.size_mb is None else args.size_mb
        if size_mb <= 0:
            ap.error("--size-mb must be positive")
        size_bytes = size_mb * 1024 * 1024

    total = size_bytes // SECTOR
    if args.part_start < 1 or args.part_start >= total:
        ap.error("--part-start must be at least 1 and below the image size")
    if total > MAX_IMAGE_SECTORS:
        ap.error("image exceeds the MBR addressable image size")
    if total - args.part_start > 0xFFFFFFFF:
        ap.error("partition exceeds the MBR sector-count limit")

    y, m, d = (int(x) for x in args.timestamp.split("-"))
    fat_date = ((y - 1980) << 9) | (m << 5) | d
    fat_time = 0

    img = FatImage(total, args.part_start, args.cluster_sectors,
                   int(args.serial, 0), (fat_date, fat_time), args.label,
                   args.fat_bits, args.writable)
    tree = collect(args.content)
    img.place_tree(tree)
    blob = img.render()

    with open(args.out, "wb") as f:
        f.write(blob)

    # Layout and manifest next to the image, so a run can be checked without
    # re-deriving anything.
    base = os.path.splitext(args.out)[0]
    with open(base + ".layout", "w") as f:
        f.write("image            %s\n" % os.path.basename(args.out))
        f.write("total bytes      %d\n" % (img.total_sectors * SECTOR))
        f.write("total sectors    %d\n" % img.total_sectors)
        f.write("partition start  %d\n" % img.part_start)
        f.write("fat type         FAT%d\n" % img.fat_bits)
        f.write("partition type   0x%02x\n" % img.part_type())
        f.write("partition sectors %d\n" % img.part_sectors)
        f.write("sectors/cluster  %d\n" % img.spc)
        f.write("reserved sectors %d\n" % img.reserved)
        f.write("fats             %d of %d sectors\n"
                % (img.num_fats, img.fat_sectors))
        if img.root_sectors:
            f.write("root directory   %d entries in %d sectors\n"
                    % (img.root_entries, img.root_sectors))
        f.write("data start       partition sector %d, LBA %d\n"
                % (img.data_start, img.part_start + img.data_start))
        f.write("clusters         %d\n" % img.clusters)
        f.write("clusters used    %d\n" % (img.next_free - 2))
        f.write("volume serial    0x%08x\n" % img.serial)
        f.write("volume label     %s\n" % img.label)

    lines = []

    def manifest(entries, prefix):
        for e in entries:
            path = prefix + "/" + e.name
            if e.is_dir:
                lines.append("dir   %s" % path)
                manifest(e.children, path)
            else:
                lines.append("file  %s  %d  %s"
                             % (path, len(e.data),
                                hashlib.sha256(e.data).hexdigest()))
    manifest(tree, "")
    with open(base + ".manifest", "w") as f:
        f.write("\n".join(lines) + "\n")

    print("image     %s" % args.out)
    print("size      %d bytes" % len(blob))
    print("sha256    %s" % hashlib.sha256(blob).hexdigest())
    print("entries   %d" % len(lines))


if __name__ == "__main__":
    main()
