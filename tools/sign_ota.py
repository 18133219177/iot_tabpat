#!/usr/bin/env python3
"""
OTA 应用层签名工具（ECDSA P-256）

生成密钥对 + 对固件签名，配合固件里的公钥验签，防止 OTA 固件被篡改。

用法：
  python sign_ota.py gen-key [--out-dir DIR]
      # 生成 ota_private.pem（私钥，勿提交）+ ota_pubkey.h（C 公钥数组）
  python sign_ota.py sign <firmware.bin> <private.pem> <out.sig>
      # 对固件做 SHA256 + ECDSA 签名，输出 64 字节 raw(r||s) 签名

私钥只存在于构建端，绝不烧录；固件只硬编码公钥。
"""
import sys, os, hashlib
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils


def gen_key(out_dir="."):
    key = ec.generate_private_key(ec.SECP256R1())
    pem = key.private_bytes(
        encoding=serialization.Encoding.PEM,
        format=serialization.PrivateFormat.PKCS8,
        encryption_algorithm=serialization.NoEncryption(),
    )
    priv_path = os.path.join(out_dir, "ota_private.pem")
    with open(priv_path, "wb") as f:
        f.write(pem)
    pub = key.public_key().public_numbers()
    raw = pub.x.to_bytes(32, "big") + pub.y.to_bytes(32, "big")
    hdr_path = os.path.join(out_dir, "ota_pubkey.h")
    with open(hdr_path, "w") as f:
        f.write("/* ECDSA P-256 公钥（64 字节 X||Y），由 sign_ota.py gen-key 生成，勿手改 */\n")
        f.write("static const uint8_t s_ota_pubkey[64] = {\n")
        for i in range(0, 64, 8):
            f.write("    " + ", ".join("0x%02X" % b for b in raw[i:i + 8]) + ",\n")
        f.write("};\n")
    print("generated %s + %s" % (priv_path, hdr_path))
    print("注意：私钥勿提交 git；公钥硬编码进固件 main.c")


def sign(bin_path, key_path, out_path):
    with open(key_path, "rb") as f:
        key = serialization.load_pem_private_key(f.read(), password=None)
    data = open(bin_path, "rb").read()
    d = hashlib.sha256(data).digest()
    # 直接传原始 data：ec.ECDSA(hashes.SHA256()) 内部会做 SHA256(data)，与固件验签的 SHA256(bin) 对齐。
    # 不要传 d（那会变成 SHA256(SHA256(bin))，与固件单次 hash 不一致，导致验签失败）。
    sig_der = key.sign(data, ec.ECDSA(hashes.SHA256()))
    r, s = utils.decode_dss_signature(sig_der)
    raw = r.to_bytes(32, "big") + s.to_bytes(32, "big")
    with open(out_path, "wb") as f:
        f.write(raw)
    print("signed %s -> %s (%d bytes, sha256=%s)" % (bin_path, out_path, len(raw), d.hex()))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)
    cmd = sys.argv[1]
    if cmd == "gen-key":
        out = "."
        if len(sys.argv) > 3 and sys.argv[2] == "--out-dir":
            out = sys.argv[3]
        gen_key(out)
    elif cmd == "sign" and len(sys.argv) == 5:
        sign(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        print(__doc__)
        sys.exit(1)
