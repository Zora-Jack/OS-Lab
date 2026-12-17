from pathlib import Path 
import sys

SECTOR_SIZE=512
APP_BASE_LOC = 0x1f2
swap_slot_count = 128
page_size = 4096
FS_START_OFFSET = 512 * 1024 * 1024
FS_DISK_SIZE = 1024 * 1024 * 1024

build_dir = Path(sys.argv[1])

kernel = (build_dir / "kernel_image").read_bytes()
apps = (build_dir /"app_image").read_bytes()

if len(kernel) < SECTOR_SIZE:
    raise SystemExit("kernel_image is smaller than one sector")

app_base_sector = int.from_bytes(kernel[APP_BASE_LOC:APP_BASE_LOC+4],byteorder="little")

app_start = app_base_sector*SECTOR_SIZE

expected_start = ((len(kernel)+SECTOR_SIZE-1)//SECTOR_SIZE)*SECTOR_SIZE

if app_start!=expected_start:
    raise SystemExit("app base dose not match kernel_image size")

with (build_dir/"image").open("wb") as disk:
    disk.write(kernel)
    disk.write(b"\0"*(app_start-len(kernel)))
    disk.write(apps)
    tail_padding = (-disk.tell()%SECTOR_SIZE)
    disk.write(b"\0"*tail_padding)
    swap_start_sector = disk.tell()//SECTOR_SIZE#加入交换区
    swap_end = disk.tell() + swap_slot_count * page_size
    if swap_end > FS_START_OFFSET:
        raise SystemExit("kernel/apps/swap exceeds FS start offset (512 MiB)")
    disk.truncate(FS_DISK_SIZE)

print(f"swap start :sector{swap_start_sector},slots:{swap_slot_count}")

print(f"kernel_image: {len(kernel)} bytes")
print(f"app_image: {len(apps)} bytes")
print(f"application base: sector {app_base_sector}")
print(f"disk image: {(build_dir / 'image').stat().st_size} bytes")