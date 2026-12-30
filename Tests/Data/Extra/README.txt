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
