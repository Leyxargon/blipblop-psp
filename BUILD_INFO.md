# 1.00 reference build

The reference EBOOT was tested on PSP-1004 with ARK-5 and 32 MB RAM. It has 1,143 embedded entries, a 113,069,301-byte DATA.PSAR and an official PSPSDK PBP envelope. Title is Blip & Blop: Balls of Steel, APP_VER=1.00, DISC_VERSION=1.00, MEMSIZE=0, PARENTAL_LEVEL=1, CATEGORY=MG. Standalone enabled. Logging, diagnostics and level jumps disabled. The reference executable and SHA-256 are identified in the [release notes](docs/RELEASE_1.00.md). See the [build guide](docs/BUILD.md) for toolchain details.

An isolated source export built from scratch with the declared Flatpak host SDL2 dependencies. Its EBOOT, PARAM.SFO, DATA.PSP, DATA.PSAR and all 1,143 resource hashes matched the original. The hardware-tested original remains the release artifact.
