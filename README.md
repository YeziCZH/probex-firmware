# ProbeX HPM53xx v0.5.0

[中文构建与接线说明](firmware/README.zh-CN.md) · [Build and wiring](firmware/README.md) · [License](LICENSE)

本源码包支持 HPM5300EVK、HPM5301EVK Lite、HSLink Pro v1.2.1、akaLink Lite 和 ProbeX OB。各板的调试接口和外设能力不同。上位机应通过协议查询可用功能。

This source release covers five HPM53xx board profiles. The SDK and toolchain are external dependencies. The release script builds images locally without accessing hardware.

## Build

Use Python 3.9+, Bash, Ninja, CMake, HPM SDK and the Andes RISC-V toolchain. Set `HPM_SDK_BASE`, `GNURISCV_TOOLCHAIN_PATH` and `HPM_SDK_TOOLCHAIN_VARIANT=nds-gcc`. The release was checked with HPM SDK 1.13.0 and GCC 14.2.0.

```sh
cd firmware
python3 scripts/build_release.py --list
python3 scripts/build_release.py --images-only
```

The default output is `firmware/dist/probex-firmware.zip`. HSLink Pro v1.2.1 requires its existing CherryUF2 loader. Use only its matching UF2 application.

## Offline checks

```sh
cd firmware
./scripts/check_portability.sh
mkdir -p ../out/firmware-api
doxygen Doxyfile
```

The portability checks report skipped stages when dependencies are missing. Set `ARM_GCC_BIN` and `ARM_GCC_SYSINC` for the optional Cortex-M7 cross-build.

## USB V2.0

[中文协议](firmware/docs/ProbeX-Protocol.zh-CN.md) · [Wire protocol](firmware/docs/ProbeX-Protocol.md) · [GPIO and SPI](firmware/docs/ProbeX-GPIO-Protocol.md)

The host must append a zero-length packet when the Bulk OUT transfer length is an exact multiple of the endpoint maximum packet size.
