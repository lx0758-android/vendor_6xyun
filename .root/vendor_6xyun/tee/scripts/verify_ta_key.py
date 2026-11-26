#!/usr/bin/env python3
#
# 校验一个已签名的 OP-TEE TA（plain 或 bootstrap）是否由指定密钥签名。
#
# 用法：
#   verify_ta_key.py <ta 文件> <key.pem>
#
# key.pem 可以是私钥也可以是公钥。脚本会：
#   1. 解析 struct shdr；bootstrap（img_type=1）会跳过 uuid+version 子头；
#   2. 用 SHA256(shdr | [uuid+version] | image) 复算 hash；
#   3. 用 openssl 做 RSA-PSS/MGF1/SHA256（salt=digest）验签。
#
# 依赖：python3 + openssl。

import struct
import subprocess
import sys
import tempfile
import pathlib
import hashlib

SHDR_MAGIC = 0x4F545348
SHDR_TA = 0
SHDR_BOOTSTRAP_TA = 1
TEE_ALG_RSASSA_PKCS1_PSS_MGF1_SHA256 = 0x70414930
SUBHDR_SIZE = 20  # uuid(16) + version(4)


def public_key_pem(key_path, workdir):
    out = workdir / "pub.pem"
    for args in (["openssl", "rsa", "-in", str(key_path), "-pubout", "-out", str(out)],
                 ["openssl", "rsa", "-pubin", "-in", str(key_path), "-pubout", "-out", str(out)]):
        r = subprocess.run(args, capture_output=True, text=True)
        if r.returncode == 0:
            return out
    sys.exit(f"错误：{key_path} 不是可解析的 RSA 密钥")


def main():
    if len(sys.argv) != 3:
        sys.exit("用法: verify_ta_key.py <ta 文件> <key.pem>")
    ta_path, key_path = sys.argv[1], sys.argv[2]
    blob = pathlib.Path(ta_path).read_bytes()
    if len(blob) < 20:
        sys.exit("错误：文件太短，不是 signed TA")

    magic, img_type, img_size, algo, hash_size, sig_size = struct.unpack("<IIIIHH", blob[:20])
    if magic != SHDR_MAGIC:
        sys.exit(f"错误：magic=0x{magic:08x}，不是 OP-TEE signed TA")
    if algo != TEE_ALG_RSASSA_PKCS1_PSS_MGF1_SHA256:
        print(f"警告：algo=0x{algo:08x} 不是 RSASSA-PSS-MGF1-SHA256", file=sys.stderr)

    sub_len = SUBHDR_SIZE if img_type == SHDR_BOOTSTRAP_TA else 0
    body = blob[20 + hash_size + sig_size:]
    if len(body) < sub_len + img_size:
        sys.exit("错误：文件内容短于 shdr 声明的 img_size")
    image = body[sub_len:sub_len + img_size]
    stored_hash = blob[20:20 + hash_size]
    signature = blob[20 + hash_size:20 + hash_size + sig_size]
    signed_blob = blob[:20] + body[:sub_len] + image

    print(f"TA:        {ta_path}")
    print(f"img_type:  {img_type} ({'bootstrap' if img_type == SHDR_BOOTSTRAP_TA else 'plain'})")
    print(f"algo:      0x{algo:08x}")
    print(f"image:     {img_size} 字节, hash={hash_size}, sig={sig_size}")

    actual_hash = hashlib.sha256(signed_blob).digest()
    if actual_hash != stored_hash:
        print("hash:      MISMATCH（文件可能被截断/修改）", file=sys.stderr)
        return 1
    print("hash:      OK")

    with tempfile.TemporaryDirectory() as td:
        work = pathlib.Path(td)
        (work / "data").write_bytes(signed_blob)
        (work / "sig").write_bytes(signature)
        pub = public_key_pem(key_path, work)
        r = subprocess.run([
            "openssl", "dgst", "-sha256", "-verify", str(pub),
            "-signature", str(work / "sig"),
            "-sigopt", "rsa_padding_mode:pss",
            "-sigopt", "rsa_pss_saltlen:digest",
            str(work / "data"),
        ], capture_output=True, text=True)
        print(f"signature: {r.stdout.strip() or r.stderr.strip()}")
        if r.returncode != 0:
            return 1
    print("结果：签名有效")
    return 0


if __name__ == "__main__":
    sys.exit(main())
