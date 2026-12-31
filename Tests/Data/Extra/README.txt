Test images generated from original sample data. These tools are only needed to reproduce the fixtures.
The SHA-1 manifest in ../image-fixtures.csv uses NFileTree's sorted name, length and content convention.
Large images are stored with gzip -n and expanded by NFixtureTest before testing the image reader.

Directory tree (also the expected extraction)
  empty            empty file
  hello.txt        NoAdZip followed by LF
  sub/note.txt     압축 해제 followed by LF, UTF-8

app.asar           @electron/asar 3.4.1 pack, verified using asar extract
fw.hex             GNU objcopy -I binary -O ihex --change-addresses=0x08004000 hello.txt fw.hex
                   objcopy -I ihex -O binary recovers 08004000.bin
tree.cramfs        mkfs.cramfs, compared with fsck.cramfs --extract
tree.ext2/3/4      mke2fs -t extN -b 1024 -m 0 -d orig tree.extN 4M, compared with debugfs rdump
parts.mbr/gpt      sfdisk, 8 MiB image with tree.ext4 at sector 2048, length 8192 sectors
mixed.wic          sfdisk, 10 MiB MBR image with mkfs.fat 1440 KiB at sector 2048 and tree.ext4 at sector 6144

Raw input for disk.* and system.sparse (Python byte expression)
  b'NoAdZip!' * 4 + bytes(4064) + b'ABCD' * 1024 + bytes(4096)
system.sparse      Android img2simg, checked with simg2img
disk.*             qemu-img convert -f raw -O FORMAT, using qcow2, vdi, vmdk and vpc (VHD)
                   Expected bytes from qemu-img convert -O raw, including VHD geometry padding.

Files for bwt/mixed/stream.zpaq, setup-*, tree.ntfs, wof.ntfs and zisofs.iso
  hello.txt, empty, sub/note.txt as above, sub/lines.txt (1000 lines "line N of the sample text"),
  sub/noise.bin (SHA-256 of the numbers 0 to 79), and a file with a long Korean name
bwt/mixed.zpaq     zpaq 7.15 add with -m2 and -m5
stream.zpaq        zpaq 7.15 add with -ms4,0ci1,1,1m (without fragments and index)
updates.zpaq       zpaq 7.15 add with -m1, and again with -m3 after a file was changed, one deleted and one added
setup-*.exe        makensis 3.09: zlib and Unicode, bzip2 /SOLID and ANSI, lzma /SOLID and Unicode. Compared with 7-Zip.
tree.ntfs          mkntfs -C (LZNT1), filled through ntfs-3g, with a hard link and a sparse file. Compared with ntfs-3g.
wof.ntfs           mkntfs, with lines.txt four times as Windows CompactOS stores it: XPRESS 4K, LZX, XPRESS 8K and 16K.
                   The packed data was made by wimlib (wimcapture --chunk-size).
zisofs.iso         mkzftree and genisoimage -R -z
udf-*              mkudffs -r 0x0201 with -m cdr (VAT), cdrw (sparing table) and hd (sectors of 512 and 4096 bytes).
                   A script added hello.txt and data.bin, and moved one packet of the cdrw image to its spare area.
mini.dmg           A small HFS+ volume from a script, because no tool for this system writes these files: fragments, hard links,
                   a symbolic link, and packed files (zlib, LZVN and LZFSE). The lzfse tool of Apple packed the data.
                   Its chunks use all methods of UDIF: ADC, zlib, bzip2, LZFSE, xz, and stored.
