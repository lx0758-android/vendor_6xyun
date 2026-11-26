#!/usr/bin/env python3
#
# 把未签名的 TA ELF 签成 OP-TEE signed TA。默认 plain（SHDR_TA），
# 可选 --bootstrap 产出带 uuid+version 的 bootstrap TA（SHDR_BOOTSTRAP_TA）。
#
# 为什么需要这个工具：
#   optee_os 3.13 的 scripts/sign_encrypt.py 默认产出的是 bootstrap TA
#   （img_type=1，SHDR_BOOTSTRAP_TA），签名头后面还带 uuid+version，
#   加载时 core 会走 check_update_version()，需要 TEE 安全存储去读写
#   ta_ver.db（core/kernel/ree_fs_ta.c）。若安全固件没有可用的存储后端，
#   这一步会失败，且错误会以 TEE_ERROR_ITEM_NOT_FOUND（0xffff000f）冒出来。
#
#   注意：core 是先验签、后走 bootstrap 分支的，所以拿到 0xffff000f 而不是
#   0xffff0008，说明签名本身已经被接受。此时改用 plain signed TA 可以
#   把“版本数据库/安全存储”从链路里排除，单独验证 TA 加载与运行。
#
# 格式（optee_os/core/include/signed_hdr.h）：
#   struct shdr { magic, img_type, img_size, algo, hash_size, sig_size }
#   file = shdr | hash | sig | image
#   其中 hash = SHA256(shdr | image)，sig = RSASSA-PSS-MGF1-SHA256(hash)
#   （SHDR_TA 没有 bootstrap 的 uuid/version 子头）
#
# 依赖：python3 + openssl 命令行（不依赖 pycryptodome），因此宿主机和容器都能跑。
#
# 用法：
#   scripts/sign_ta.py \
#       --key <TA_DEV_KIT_DIR>/keys/default_ta.pem \
#       --in  out/ta/<uuid>.stripped.elf \
#       --out out/ta/<uuid>.plain.ta
#
#   # bootstrap 格式（与 sign_encrypt.py 一致，用于对照）
#   scripts/sign_ta.py --bootstrap \
#       --uuid 8aaaf200-2450-11e4-abe2-0002a5d5c51b --version 0 \
#       --key <TA_DEV_KIT_DIR>/keys/default_ta.pem \
#       --in  out/ta/<uuid>.stripped.elf \
#       --out out/ta/<uuid>.bootstrap.ta

import argparse
import hashlib
import struct
import subprocess
import sys
import tempfile
import os
import uuid as uuidlib

SHDR_MAGIC = 0x4F545348
SHDR_TA = 0
SHDR_BOOTSTRAP_TA = 1
TEE_ALG_RSASSA_PKCS1_PSS_MGF1_SHA256 = 0x70414930
HASH_SIZE = 32  # SHA-256
HELLO_WORLD_UUID = "8aaaf200-2450-11e4-abe2-0002a5d5c51b"


def key_size_bytes(key_path):
    # RSA 公钥模数的字节数：openssl 输出的 modulus 是十六进制字符串
    out = subprocess.run(
        ["openssl", "rsa", "-in", key_path, "-noout", "-modulus"],
        check=True, capture_output=True, text=True).stdout
    hex_modulus = out.strip().split("=", 1)[1]
    return len(hex_modulus) // 2


def sign_pss_sha256(key_path, data):
    """对 data 做 SHA256 后用 RSASSA-PSS（salt 长度 = 摘要长度）签名。"""
    with tempfile.NamedTemporaryFile(delete=False) as f:
        f.write(data)
        data_path = f.name
    try:
        out_path = data_path + ".sig"
        subprocess.run(
            ["openssl", "dgst", "-sha256",
             "-sign", key_path,
             "-sigopt", "rsa_padding_mode:pss",
             # 与 optee_os/scripts/sign_encrypt.py 的 pss.new(key) 默认一致：
             # salt 长度取摘要长度
             "-sigopt", "rsa_pss_saltlen:digest",
             "-out", out_path, data_path],
            check=True)
        with open(out_path, "rb") as f:
            return f.read()
    finally:
        os.unlink(data_path)
        if os.path.exists(data_path + ".sig"):
            os.unlink(data_path + ".sig")


def main():
    ap = argparse.ArgumentParser(description="签出 plain / bootstrap 格式的 signed TA")
    ap.add_argument("--key", required=True, help="RSA 私钥（PEM）")
    ap.add_argument("--in", dest="infile", required=True,
                    help="未签名的 TA ELF（*.stripped.elf）")
    ap.add_argument("--out", dest="outfile", required=True, help="输出 .ta")
    ap.add_argument("--bootstrap", action="store_true",
                    help="产出 bootstrap 格式（img_type=1，带 uuid+version），与 sign_encrypt.py 一致")
    ap.add_argument("--uuid", default=HELLO_WORLD_UUID,
                    help=f"bootstrap 的 TA UUID（默认 {HELLO_WORLD_UUID}）")
    ap.add_argument("--version", type=int, default=0,
                    help="bootstrap 的 ta_version（默认 0）")
    args = ap.parse_args()

    with open(args.infile, "rb") as f:
        img = f.read()
    if img[:4] != b"\x7fELF":
        sys.exit(f"错误：{args.infile} 不是 ELF 文件")

    sig_len = key_size_bytes(args.key)
    img_type = SHDR_BOOTSTRAP_TA if args.bootstrap else SHDR_TA
    shdr = struct.pack("<IIIIHH", SHDR_MAGIC, img_type, len(img),
                       TEE_ALG_RSASSA_PKCS1_PSS_MGF1_SHA256, HASH_SIZE, sig_len)

    # 哈希范围与 3.13 core 一致：
    #   plain:     shdr | image
    #   bootstrap: shdr | uuid | version | image
    sub_hdr = b""
    if args.bootstrap:
        sub_hdr = uuidlib.UUID(args.uuid).bytes + struct.pack("<I", args.version)

    signed_blob = shdr + sub_hdr + img
    digest = hashlib.sha256(signed_blob).digest()
    sig = sign_pss_sha256(args.key, signed_blob)
    if len(sig) != sig_len:
        sys.exit(f"错误：签名长度 {len(sig)} 与模数字节数 {sig_len} 不一致")

    with open(args.outfile, "wb") as f:
        f.write(shdr)
        f.write(digest)
        f.write(sig)
        f.write(sub_hdr)
        f.write(img)

    print(f"写出 {args.outfile}")
    print(f"  img_type={img_type} ({'SHDR_BOOTSTRAP_TA' if args.bootstrap else 'SHDR_TA'})  "
          f"img_size={len(img)}  hash={HASH_SIZE}  sig={sig_len}")
    if args.bootstrap:
        print(f"  bootstrap: uuid={args.uuid} version={args.version}")
    else:
        print("  注意：此格式不经过 ta_ver.db 版本检查（无 bootstrap 子头）")


if __name__ == "__main__":
    main()