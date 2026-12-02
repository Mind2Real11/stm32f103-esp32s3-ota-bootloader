import struct
import zlib
from pathlib import Path

APP_START = 0x08004000
INFO_START = 0x0800FC00


def read_app(path):
    if not path.exists():
        raise FileNotFoundError(f"Build the STM32 App target first: {path}")
    base = 0
    data = {}
    for line in path.read_text(encoding="ascii").splitlines():
        if not line.strip():
            continue
        row = bytes.fromhex(line[1:])
        if not line.startswith(":") or len(row) != row[0] + 5 or sum(row) % 256:
            raise ValueError(f"Invalid Intel HEX record in {path}")
        offset = int.from_bytes(row[1:3], "big")
        payload = row[4:-1]
        if row[3] == 0:
            for index, value in enumerate(payload):
                address = base + offset + index
                if not APP_START <= address < INFO_START or address in data:
                    raise ValueError(f"Invalid App address: 0x{address:08X}")
                data[address] = value
        elif row[3] in (2, 4):
            base = int.from_bytes(payload, "big") << (4 if row[3] == 2 else 16)
        elif row[3] == 1:
            break
    else:
        raise ValueError(f"Missing Intel HEX EOF: {path}")
    if not data or min(data) != APP_START or max(data) - APP_START < 9:
        raise ValueError(f"Missing STM32 App vectors: {path}")
    return bytes(data.get(address, 0xFF) for address in range(APP_START, max(data) + 1))


def hex_record(offset, kind, payload):
    row = struct.pack(">BHB", len(payload), offset, kind) + payload
    return ":" + (row + bytes([-sum(row) % 256])).hex().upper()


def write_if_changed(path, data):
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)


def prepare(project):
    app_dir = project.parent / "project" / "MDK-ARM" / "App"
    image = read_app(app_dir / "App.hex")
    crc = zlib.crc32(image)
    body = struct.pack("<HHII", 0x544F, 3, len(image), crc)
    info = body + struct.pack("<IHH", zlib.crc32(body), 0xFFFF, 0)
    lines = [hex_record(0, 4, struct.pack(">H", APP_START >> 16))]
    for address, data in ((APP_START, image), (INFO_START, info)):
        for offset in range(0, len(data), 16):
            lines.append(hex_record((address + offset) & 0xFFFF, 0, data[offset:offset + 16]))
    lines.append(hex_record(0, 1, b""))
    write_if_changed(project / "stm32_app.bin", image)
    write_if_changed(app_dir / "App_with_ota_info.hex", ("\n".join(lines) + "\n").encode("ascii"))
    print(f"STM32 test image: {len(image)} bytes, CRC32=0x{crc:08X}")


if __name__ == "__main__":
    prepare(Path(__file__).resolve().parents[1])
else:
    Import("env")
    prepare(Path(env.subst("$PROJECT_DIR")).resolve())
