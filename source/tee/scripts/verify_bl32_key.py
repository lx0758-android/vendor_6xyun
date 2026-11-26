#!/usr/bin/env python3
#
# 判定某个 BL32 二进制里内置的 TA 验签公钥，是不是我们手上这把。
#
# 原理：OP-TEE 把 keys/default_ta.pem 的公钥模数编译成常量
# （core/crypto/signed_hdr.c 里的 ta_pub_key_modulus / ta_pub_key_modulus_size），
# 它就以原始字节形式躺在 BL32 的只读数据里。因此只要把候选私钥的模数取出来，
# 在 BL32 里按字节搜一遍即可：命中 = 这把私钥签的 TA 会被它接受。
#
# 用法（在容器里）：
#   scripts/verify_bl32_key.py <bl32 文件> <候选密钥.pem> [更多.pem...]
#
# 说明：
# * 候选密钥可以是私钥或公钥 PEM（脚本两种都试）；
# * 同时按大端、小端两种顺序搜索，并会尝试剥离 ELF 的地址偏移无关性（纯字节搜索）；
# * 若 BL32 带符号表，会额外打印 ta_pub_key_modulus 的符号大小与位置。

import subprocess
import sys
import os
import struct


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def modulus_bytes(pem):
    """返回 (n_bytes_be, bits)。私钥/公钥 PEM 都支持。"""
    for args in (["openssl", "rsa", "-in", pem, "-noout", "-modulus"],
                 ["openssl", "rsa", "-pubin", "-in", pem, "-noout", "-modulus"]):
        r = run(args)
        if r.returncode == 0 and "=" in r.stdout:
            hexmod = r.stdout.strip().split("=", 1)[1]
            if len(hexmod) % 2:
                hexmod = "0" + hexmod
            b = bytes.fromhex(hexmod)
            b = b.lstrip(b"\x00")  # 去掉前导 0
            return b, len(b) * 8
    return None, None


def elf_symbols(path):
    """如果 readelf 可用，返回 {name: (size, offset_info)}。"""
    r = run(["readelf", "-sW", path])
    out = {}
    if r.returncode != 0:
        return out
    for line in r.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 8 and parts[3] == "OBJECT":
            try:
                size = int(parts[2])
                value = int(parts[1], 16)
            except ValueError:
                continue
            name = parts[7]
            out.setdefault(name, (size, value))
    return out


def main():
    if len(sys.argv) < 3:
        sys.exit("用法: verify_bl32_key.py <bl32> <key.pem> [key2.pem ...]")

    bl32_path = sys.argv[1]
    keys = sys.argv[2:]

    with open(bl32_path, "rb") as f:
        blob = f.read()
    if len(blob) >= 20 and struct.unpack("<I", blob[:4])[0] == 0x4F545348:
        print(f"参考数据: {bl32_path}  ({len(blob)} 字节) 是一个已签名的 TA，不是 BL32。")
        print("  本脚本只在 BL32 的只读数据里搜索内置验签公钥的模数；")
        print("  TA 文件里只有签名，没有公钥模数，所以一定不会命中。")
        print(f"  要校验 TA 签名，请用: scripts/verify_ta_key.py {bl32_path} <key.pem>")
        return 2

    is_elf = blob[:4] == b"\x7fELF"
    print(f"参考数据: {bl32_path}  ({len(blob)} 字节)"
          f"{'（ELF）' if is_elf else '（非 ELF，按字节比对）'}")

    if is_elf:
        syms = elf_symbols(bl32_path)
        for name in ("ta_pub_key_modulus", "ta_pub_key_modulus_size",
                     "ta_pub_key_exponent"):
            if name in syms:
                size, value = syms[name]
                print(f"  符号 {name}: size={size} vaddr=0x{value:x}")
            else:
                print(f"  符号 {name}: 未找到（可能已 strip）")

    any_match = False
    for pem in keys:
        if not os.path.exists(pem):
            print(f"\n[跳过] {pem} 不存在")
            continue
        n, bits = modulus_bytes(pem)
        if n is None:
            print(f"\n[跳过] {pem} 不是可解析的 RSA 密钥")
            continue
        print(f"\n候选密钥: {pem}   RSA-{bits}  ({len(n)} 字节模数)")

        hits = []
        if n in blob:
            hits.append("大端")
        if n[::-1] in blob:
            hits.append("小端")
        # 有些构建会把模数存成 4 字节对齐的数组，前导零被补齐
        padded = b"\x00" * ((4 - len(n) % 4) % 4) + n
        if padded != n and padded in blob:
            hits.append("4 字节对齐(带前导零)")

        if hits:
            any_match = True
            print(f"  >>> 命中：{', '.join(hits)}。")
        else:
            print("  >>> 未命中。")

    if not any_match:
        print("\n结论：提供的候选密钥都不在参考数据里。")
        print("如果参考数据是 BL32：说明它不信任这些密钥，需要厂商提供对应的私钥；")
        print("或换开源 BL32 自建密钥。")

    return 0


if __name__ == "__main__":
    sys.exit(main())