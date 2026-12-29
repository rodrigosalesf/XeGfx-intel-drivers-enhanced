#!/usr/bin/env python3
"""Compile the actual feedback + commit methods. No Metal device, queue or GPU access."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile
import os

def command(args):
    return subprocess.run([str(p) for p in args], check=True)

def main():
    here = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", nargs="?", type=Path, default=here.parents[1],
                        help="XeGfx source root containing plugin/NVMTLMetal4.m")
    parser.add_argument("--san", choices=("address,undefined", "thread", "none"), default="none")
    parser.add_argument("--work", type=Path, help="directory for the ephemeral harness")
    options = parser.parse_args()
    plug = options.source.resolve() / "plugin"
    target = plug / "NVMTLMetal4.m"
    src = target.read_text()
    start = src.index("// ---- commit feedback")
    end = src.index("// Queue-level waits and signals", start)
    section = src[start:end]
    for token in ("@interface NVMTL4Queue", "@implementation NVMTL4Queue",
                  "- (void)commit:", " options:", "addCompletedHandler:"):
        if token not in section:
            raise ValueError(f"fixture needs review, missing {token!r}")
    # The old classifier can return objects which cannot be called as blocks on Tahoe.
    # Exercise that path without invoking the result; then use a real array of block
    # objects to test the remainder of its queue code in a separate executable.
    old = "nvmtl_m4_feedback_handlers(" in section
    print("NVMTLMetal4.m sha256=" + hashlib.sha256(target.read_bytes()).hexdigest(),
          "adapter=" + ("upstream" if old else "revised"), "san=" + options.san, flush=True)
    with tempfile.TemporaryDirectory(prefix="xe-feedback-", dir=options.work) as tmp:
        root = Path(tmp)
        (root / "commit.inc").write_text(section + '\n@end\n')
        flags = ["xcrun", "clang", "-arch", "x86_64", "-mmacosx-version-min=26.0",
                 "-fobjc-arc", "-fblocks", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                 "-Wno-protocol", "-Wno-unused-parameter", "-Wno-incomplete-implementation",
                 "-Wno-objc-protocol-method-implementation", "-Wno-objc-missing-property-synthesis",
                 "-I", root, "-I", plug, "-framework", "Foundation", "-framework", "Metal",
                 "-O1", "-g"]
        if options.san != "none":
            flags += ["-fsanitize=" + options.san, "-fno-sanitize-recover=all"]
        failures = []
        for mode in (["CHECK_CLASSIFIER", "ARRAY_OPTIONS"] if old else ["REAL_OPTIONS"]):
            exe = root / mode
            command(flags + ["-D" + mode + "=1", here / "feedback_queue.m", "-o", exe])
            result = subprocess.run([exe], timeout=45, env={**os.environ, "XEGFX_FLUID_FEEDBACK": "1"})
            if result.returncode < 0 or result.returncode > 1:
                raise RuntimeError(f"{mode} failed unexpectedly with status {result.returncode}")
            if result.returncode:
                failures.append(mode)
        print("FAILED: " + ", ".join(failures) if failures else "PASS: real options + host completions")
        return int(bool(failures))

if __name__ == "__main__":
    raise SystemExit(main())
