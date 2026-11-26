#!/usr/bin/env bash
#
# Gatekeeper TA 出树构建（RK3568 / OP-TEE 4.11）
#
# 与 KeyMint TA 相同：AOSP 构建只消费 vendor/6xyun/source/tee/prebuilts/ 下的 .ta，
# 不在 m 里跑 Rust/cargo、TA dev kit 和签名工具链。需要更新 TA 时手动执行。
#
# Gatekeeper TA 与 KeyMint TA 共用同一份 TA 源码树（common、rust、
# optee_channel），区别只在 cargo 目标目录、UUID 与签名脚本。
#
# 依赖（均在 AOSP 树内）：
#   vendor/6xyun/source/tee/baylibre_ta_gatekeeper    Gatekeeper TA crate
#   vendor/6xyun/source/tee/baylibre_common_optee       common / channel
#   vendor/6xyun/source/tee/baylibre_common_optee/lib_teaclave_sdk TA 侧 optee-utee
#   vendor/6xyun/source/tee/baylibre_common_optee/lib_crates      crates.io 依赖（两个 TA 共用）
#   AOSP system/gatekeeper/rust/{ta,wire}  gk-ta / gk-wire
#   AOSP system/security/hals/{wire,derive} hal-wire
#   OP-TEE TA dev kit（OPTEE_DEV_KIT_DIR，或 OPTEE_OS 的默认导出路径）
#   prebuilts/{rust-toolchain,clang,build-tools} AOSP 工具链
#   python3 + openssl（sign_ta.py 用 openssl 做 RSA-PSS）
#
# 用法：
#   vendor/6xyun/source/tee/scripts/build_gatekeeper_ta.sh
#
# 可用环境变量覆盖：
#   OPTEE_DEV_KIT_DIR   TA dev kit 目录
#   OPTEE_TA_SIGN_KEY   TA 签名私钥（默认 $OPTEE_OS/keys/default_ta.pem）
#   OUT_DIR             构建目录，默认 AOSP out/6xyun/optee-gatekeeper-ta
#   TA_SRC / TEACLAVE / VENDOR_CRATES
#
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
die() { echo "错误: $*" >&2; exit 1; }
info() { echo "==> $*"; }

find_aosp_root() {
    local d="$SCRIPT_DIR"
    while [ "$d" != "/" ]; do
        if [ -f "$d/build/make/core/main.mk" ]; then
            echo "$d"; return 0
        fi
        d="$(dirname "$d")"
    done
    return 1
}

AOSP_ROOT="${AOSP_ROOT:-${ANDROID_BUILD_TOP:-}}"
if [ -z "$AOSP_ROOT" ]; then
    AOSP_ROOT="$(find_aosp_root)" || die "找不到 AOSP 根目录，请设置 AOSP_ROOT"
fi

TEE_DIR="$(cd "$SCRIPT_DIR/.." && pwd -P)"
TA_SRC="${TA_SRC:-$TEE_DIR/baylibre_ta_gatekeeper}"
COMMON="${COMMON:-$TEE_DIR/baylibre_common_optee}"
TEACLAVE="${TEACLAVE:-$COMMON/lib_teaclave_sdk}"
VENDOR_CRATES="${VENDOR_CRATES:-$COMMON/lib_crates}"
# TA dev kit 是构建期依赖，不入库。
if [ -n "${OPTEE_DEV_KIT_DIR:-}" ]; then
    DEV_KIT="$OPTEE_DEV_KIT_DIR"
elif [ -n "${OPTEE_OS:-}" ]; then
    DEV_KIT="$OPTEE_OS/out/arm-plat-rockchip/export-ta_arm64"
else
    DEV_KIT=""
fi
# dev kit 内不保存私钥；默认使用外部 optee_os 的项目密钥。
if [ -n "${OPTEE_TA_SIGN_KEY:-}" ]; then
    SIGN_KEY="$OPTEE_TA_SIGN_KEY"
elif [ -n "${OPTEE_OS:-}" ]; then
    SIGN_KEY="$OPTEE_OS/keys/default_ta.pem"
else
    SIGN_KEY=""
fi
# 注意：构建副本不能放在 tee/out，Soong 会递归扫描其中的 Android.bp
# 并报“模块重复定义”。这里仍用 AOSP 的 out/。
OUT_DIR="${OUT_DIR:-$AOSP_ROOT/out/6xyun/optee-gatekeeper-ta}"
PREBUILT_DIR="$TEE_DIR/prebuilts"

TA_UUID="4d573443-6a56-4272-ac6f-2425af9ef9bb"
TA_FILE="$TA_UUID.ta"

# plain TA：Gatekeeper 虽然不在 early_hal 阶段加载，但不需要版本库；
# 与 KeyMint 一样避开 ta_ver.db，减少对 REE FS 的依赖。
SIGN_SCRIPT="$TEE_DIR/scripts/sign_ta.py"

PYTHON="${PYTHON:-}"
if [ -z "$PYTHON" ]; then
    for cand in \
        "$AOSP_ROOT/prebuilts/build-tools/path/linux-x86/python3" \
        "$(command -v python3 2>/dev/null || true)"; do
        [ -n "$cand" ] && [ -x "$cand" ] && { PYTHON="$cand"; break; }
    done
fi
[ -n "$PYTHON" ] || die "需要 python3（用于改写 Cargo 路径与打印 TA 头）"
command -v openssl >/dev/null 2>&1 || die "需要 openssl（sign_ta.py 用 RSA-PSS 签名）"

[ -f "$TA_SRC/Cargo.toml" ] || die "TA 源码不存在: $TA_SRC"
for dep in \
    "$COMMON/ta_common/Cargo.toml" \
    "$COMMON/const_oid/Cargo.toml" \
    "$COMMON/optee_channel/optee-ipc-ta/Cargo.toml" \
    "$COMMON/optee_channel/optee-logger-ta/Cargo.toml"; do
    [ -f "$dep" ] || die "缺少 TA 公共依赖: $dep
  baylibre_common_optee 不完整，检查 repo 同步或目录是否被裁剪。"
done
[ -f "$TEACLAVE/optee-utee/Cargo.toml" ] || die "缺少 Teaclave SDK: $TEACLAVE/optee-utee/Cargo.toml
  应由 baylibre_common_optee/lib_teaclave_sdk 提供；不要再指向 external/rust。"
TEACLAVE="$(cd "$TEACLAVE" && pwd -P)"
[ -d "$VENDOR_CRATES" ] || die "缺少 vendored crates: $VENDOR_CRATES
  应由 baylibre_common_optee/lib_crates 提供。"
[ -n "$DEV_KIT" ] && [ -f "$DEV_KIT/mk/ta_dev_kit.mk" ] || die '未找到 TA dev kit。
请设置 OPTEE_DEV_KIT_DIR，或设置 OPTEE_OS 指向 optee_os 源码树后重试：
  export OPTEE_OS=/path/to/optee_os
  make -C "$OPTEE_OS" -j$(nproc) CROSS_COMPILE32=arm-linux-gnueabihf- \
    CROSS_COMPILE64=aarch64-linux-gnu- PLATFORM=rockchip PLATFORM_FLAVOR=rk3568 \
    TA_SIGN_KEY=keys/default_ta.pem CFG_INSECURE=y CFG_CC_OPT_LEVEL=2 \
    CFG_CRYPTO_SIZE_OPTIMIZATION=n CFG_CORE_STACK_PROTECTOR=y all
  export OPTEE_DEV_KIT_DIR="$OPTEE_OS/out/arm-plat-rockchip/export-ta_arm64"'
[ -n "$SIGN_KEY" ] && [ -f "$SIGN_KEY" ] || die "TA 签名私钥不存在。请设置 OPTEE_TA_SIGN_KEY，或 OPTEE_OS/keys/default_ta.pem"
for dep in "$AOSP_ROOT/system/gatekeeper/rust/ta" "$AOSP_ROOT/system/gatekeeper/rust/wire"            "$AOSP_ROOT/system/security/hals/wire" "$AOSP_ROOT/system/security/hals/derive"            "$AOSP_ROOT/external/rust/android-crates-io"; do
    [ -d "$dep" ] || die "缺少 AOSP 依赖: $dep"
done
[ -x "$PYTHON" ] || die "python 不可用: $PYTHON"

CLANG_DIR="$(find "$AOSP_ROOT/prebuilts/clang/host/linux-x86" -maxdepth 1 -type d -name 'clang-*' 2>/dev/null \
    | while read -r d; do [ -x "$d/bin/clang" ] && echo "$d"; done | sort -V | tail -1)"
[ -n "$CLANG_DIR" ] || die "找不到可用的 AOSP clang（要求 <dir>/bin/clang 可执行）：
  检查 $AOSP_ROOT/prebuilts/clang/host/linux-x86/clang-*/bin/clang
  有些 AOSP 树的 clang-stable/ 只有 llvm 工具，没有 clang 命令。"
CLANG_BIN="$CLANG_DIR/bin/"

MAKE="$AOSP_ROOT/prebuilts/build-tools/linux-x86/bin/make"
[ -x "$MAKE" ] || MAKE="make"

info "AOSP 根目录: $AOSP_ROOT"
info "TA 源码:     $TA_SRC"
info "dev kit:     $DEV_KIT"
info "输出目录:    $OUT_DIR"

rm -rf "$OUT_DIR/src" "$OUT_DIR/ta"
mkdir -p "$OUT_DIR/src"

# 源码在 tee/baylibre_ta_* 与 tee/baylibre_common_optee 直接维护；构建时复制到
# out 再改写路径，保证 Cargo 解析出的 path 依赖只落在 out 内。
# 只复制 common 的代码目录；SDK 与 crates 用软链接/源目录，避免每次复制几十 MB。
cp -a "$TA_SRC" "$OUT_DIR/src/"
mkdir -p "$OUT_DIR/src/baylibre_common_optee"
cp -a "$COMMON/ta_common" "$COMMON/const_oid" "$COMMON/optee_channel" "$OUT_DIR/src/baylibre_common_optee/"
ln -sfn "$TEACLAVE" "$OUT_DIR/src/baylibre_common_optee/lib_teaclave_sdk"
"$PYTHON" - "$OUT_DIR/src" "$AOSP_ROOT" "$TEACLAVE" <<'PY'
import pathlib, re, sys

root = pathlib.Path(sys.argv[1])
top = sys.argv[2]
teaclave = sys.argv[3]
for p in root.rglob('Cargo.toml'):
    s = p.read_text()
    s = re.sub(r'(?:\.\./)+external/rust/teaclave-trustzone-sdk', teaclave, s)
    s = re.sub(r'(?:\.\./)+system/gatekeeper', top + '/system/gatekeeper', s)
    s = re.sub(r'(?:\.\./)+system/security/hals', top + '/system/security/hals', s)
    s = re.sub(r'(?:\.\./)+system/keymint', top + '/system/keymint', s)
    s = re.sub(r'(?:\.\./)+external/rust/android-crates-io',
               top + '/external/rust/android-crates-io', s)
    p.write_text(s)
PY

# 上游 Gatekeeper 的 Cargo.lock 与本地 vendored 版本不一致（例如 lock 要
# bitflags 2.11，vendor 里是 2.13）；删掉 lock，让 cargo 在离线 vendor 中重新解析。
rm -f "$OUT_DIR/src/baylibre_ta_gatekeeper/Cargo.lock"

# crates.io 依赖使用 vendored sources
mkdir -p "$OUT_DIR/src/.cargo"
cat > "$OUT_DIR/src/.cargo/config.toml" <<EOF
[source.crates-io]
replace-with = "vendored-sources"

[source.vendored-sources]
directory = "$VENDOR_CRATES"
EOF

info "构建 TA"
"$MAKE" -j"$(nproc)" -C "$OUT_DIR/src/baylibre_ta_gatekeeper" \
    O="$OUT_DIR/ta" \
    ANDROID_ROOT="$AOSP_ROOT" \
    TA_DEV_KIT_DIR="$DEV_KIT" \
    TA_SIGN_KEY="$SIGN_KEY" \
    OPTEE_CLANG_COMPILER_PATH="$CLANG_BIN" \
    PYTHON3="$PYTHON" \
    CARGO_LOCK_ARG="" \
    SIGN="$SIGN_SCRIPT"

[ -f "$OUT_DIR/ta/$TA_FILE" ] || die "未生成 $OUT_DIR/ta/$TA_FILE"

mkdir -p "$PREBUILT_DIR"
cp -f "$OUT_DIR/ta/$TA_FILE" "$PREBUILT_DIR/$TA_FILE"
info "已更新预编译 TA: $PREBUILT_DIR/$TA_FILE"

"$PYTHON" - "$PREBUILT_DIR/$TA_FILE" <<'PY'
import struct, sys
p = sys.argv[1]
d = open(p, 'rb').read(20)
magic, img_type, img_size, algo, hs, ss = struct.unpack('<IIIIHH', d)
print(f"    magic=0x{magic:08x} img_type={img_type} img_size={img_size} "
      f"algo=0x{algo:08x} sig={ss}")
PY