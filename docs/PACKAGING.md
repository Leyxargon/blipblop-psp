# Standalone packaging

The 1.00 is a single EBOOT.PBP. CMake invokes PSPSDK's `psp-prxgen`, `mksfoex` and `pack-pbp`. The standard DATA.PSAR slot contains BBAR v1. The archive has a 16-byte header, a sorted table of 12-byte entries and NUL-terminated logical paths. Each entry carries the name offset, a DATA.PSAR-relative offset and a length, all little-endian 32-bit integers. Byte-identical files share ranges. SHA-256 is checked offline against each runtime asset.

`port/src/resources.cpp` mounts the EBOOT from the launch path and retains about 58 KiB of index in RAM. It uses binary search and a separately opened, bounded file handle per resource. Seek and streaming use each handle’s own cursor. The game reads requested ranges and retains existing packed formats, Ogg paging and PCM pools. Keep the archive streamed and self-contained. Extracting it, loading it all into RAM, or depending on loose assets compromises 32 MB hardware or standalone installation. Profiles remain outside the EBOOT in PSP Savedata.

Preserve CATEGORY=MG, title, icons, PARENTAL_LEVEL=1 and MEMSIZE=0. Both APP_VER and DISC_VERSION are 1.00. The tested ARK-5 XMB omits the version row for this title. The firmware’s exact internal condition is unverified. Use the existing packer flow and avoid post-build rewrites to the PBP. [Build and verification](BUILD.md) · [Release notes](RELEASE_1.00.md)
