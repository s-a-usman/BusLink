#!/usr/bin/env python3
"""Make and sign BusLink firmware updates.

  python tools/release.py new-key KEY.pem
      Once. Creates the private key and writes its public half into
      include/update_key.h. Keep KEY.pem outside this repository and backed up:
      without it, units in the field can't be updated remotely.

  python tools/release.py sign KEY.pem VERSION URL [firmware.bin]
      Signs a build. Writes VERSION.blupdate for the setup page and prints the
      details the server needs. URL is where firmware.bin will be hosted.

Needs: pip install cryptography
"""
import base64
import hashlib
import json
import pathlib
import sys

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

ROOT = pathlib.Path(__file__).resolve().parent.parent
SLOT_SIZE = 0x190000  # one firmware slot in partitions.csv


def new_key(path):
    target = pathlib.Path(path).resolve()
    if ROOT.parent in target.parents:
        sys.exit("Choose a place outside the repository for the private key.")
    if target.exists():
        sys.exit(f"{target} already exists. It was not changed.")
    key = ec.generate_private_key(ec.SECP256R1())
    with open(target, "xb") as f:
        target.chmod(0o600)
        f.write(key.private_bytes(
            serialization.Encoding.PEM,
            serialization.PrivateFormat.PKCS8,
            serialization.NoEncryption()))
    public = key.public_key().public_bytes(
        serialization.Encoding.PEM,
        serialization.PublicFormat.SubjectPublicKeyInfo).decode()
    header = ROOT / "include" / "update_key.h"
    lines = header.read_text().split("#define UPDATE_PUBLIC_KEY")[0]
    header.write_text(f'{lines}#define UPDATE_PUBLIC_KEY R"({public})"\n')
    print(f"Private key: {target}. Back it up somewhere safe.")
    print(f"Public key written to {header}. Rebuild and load it by USB once.")


def sign(key_path, version, url, image_path=None):
    image = pathlib.Path(image_path or ROOT / ".pio/build/tracker/firmware.bin").read_bytes()
    if image[:1] != b"\xe9":
        sys.exit("That is not an ESP32 firmware file.")
    if len(image) > SLOT_SIZE:
        sys.exit("The firmware is too big for its slot.")
    if version.encode() not in image:
        sys.exit(f"The build doesn't contain version {version}. Set FW_VERSION and rebuild.")
    if not url.startswith("https://"):
        sys.exit("The URL must start with https://")
    key = serialization.load_pem_private_key(pathlib.Path(key_path).read_bytes(), None)
    signature = key.sign(image, ec.ECDSA(hashes.SHA256()))
    out = pathlib.Path(f"{version}.blupdate")
    out.write_bytes(image + signature + bytes([len(signature)]) + b"BLS1")
    print(f"Setup page file: {out}")
    print("For the server:")
    print(json.dumps({
        "ver": version,
        "url": url,
        "size": len(image),
        "sha256": hashlib.sha256(image).hexdigest(),
        "sig": base64.b64encode(signature).decode(),
    }, indent=2))


if __name__ == "__main__":
    args = sys.argv[1:]
    if len(args) == 2 and args[0] == "new-key":
        new_key(args[1])
    elif len(args) in (4, 5) and args[0] == "sign":
        sign(*args[1:])
    else:
        sys.exit(__doc__)
