#!/bin/bash
# NvGfx: build the shader translator dylib (libnvmtl_translate.dylib, Metal AIR -> SPIR-V; LGPL, metal2vulkan fork) from
# this checkout, like NullMoth's build/build_xlate.sh. Check the pinned public ABI
# and optionally an additional reference dylib or directory (NVGFX_REF_PKGROOT). Needs rustup stable (>= 1.87), or XEGFX_RUST set to a toolchain folder.
# <wtl> project: xegfx | author: watchthelight </wtl>
set -euo pipefail
export PATH=${XEGFX_RUST:+$XEGFX_RUST/bin:}$HOME/.cargo/bin:/usr/bin:/bin:/usr/sbin:/sbin
R=$(cd "$(dirname "$0")/.." && pwd)
X=$R/translator
O=${XEGFX_OUT:-$HOME/src/XeGfx-build}/xlate; mkdir -p "$O"
REF=${NVGFX_REF_PKGROOT:-}
export RUSTFLAGS="--remap-path-prefix=$X=/src --remap-path-prefix=$HOME/.cargo=/cargo --remap-path-prefix=$HOME=/build"
cd "$X"
# Use the system strip below. Some x86_64 Rust toolchains cannot load
# libLLVM.dylib from rust-objcopy when stripping cdylibs on Darwin.
CARGO_PROFILE_RELEASE_STRIP=none cargo build --locked --release --manifest-path wrapper/Cargo.toml --target-dir "$O/target" > "$O/cargo.log" 2>&1 || { echo "cargo build failed: $O/cargo.log"; tail -20 "$O/cargo.log"; exit 4; }
D=$O/libnvmtl_translate.dylib
cp "$O/target/release/libnvmtl_translate.dylib" "$D"; strip -S "$D"
install_name_tool -id @rpath/libnvmtl_translate.dylib "$D" 2>/dev/null; codesign -f -s - "$D" 2>/dev/null
bash "$R/build/check_xlate.sh" "$D" "$REF"
echo "libnvmtl_translate $(git -C "$R" rev-parse --short HEAD) sha $(shasum -a256 "$D" | cut -c1-12)"
echo "$D"
