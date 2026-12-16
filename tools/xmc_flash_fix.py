# The ESP32-S3 boards have an XMC flash chip with ID 20 70 18. ESP-IDF 5.2.1's bootloader doesn't
# know type 0x70 and reboots for ever ("XMC flash startup fail"). This compiles a patched copy of
# bootloader_flash.c for this project only; the shared framework is not changed.
import os

Import("env")

NAME = "bootloader_flash.c"
OLD = "    } else if (mfid == 0x50) {"
NEW = """    } else if (mfid == 0x70) { // added by tools/xmc_flash_fix.py
        if (cpid >= 0x17 && cpid <= 0x19) {
            matched = true;
        }
""" + OLD


def patched(source):
    with open(source, encoding="utf-8") as f:
        text = f.read()
    if text.count(OLD) != 1:
        raise SystemExit("xmc_flash_fix.py: %s has changed, check the patch" % source)
    out = os.path.join(env.subst("$PROJECT_BUILD_DIR"), "xmc_flash_fix", NAME)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text.replace(OLD, NEW))
    print("xmc_flash_fix: using patched", NAME)
    return out


def static_object(env, target=None, source=None, **kw):
    if isinstance(source, str) and os.path.basename(source) == NAME:
        source = patched(source)
    return env["BUILDERS"]["StaticObject"](env, target=target, source=source, **kw)


env.AddMethod(static_object, "StaticObject")
