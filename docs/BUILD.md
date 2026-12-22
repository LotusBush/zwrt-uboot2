# 编译前置与命令（BUILD）

## 前置

- aarch64 musl 交叉工具链（默认）：
  `/home/work/zx21973x/Project/openwrt/ZWRT-mainline/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin`
  （可用环境变量 `LL_TOOLCHAIN` 覆盖）
- python3（`mkimage_standalone.py` 生成 uImage 封装）
- 不需要网络、不需要 U-Boot 源码树。

## 命令

```bash
scripts/build.sh g7615            # 构建 G7615
scripts/build.sh g7615 --publish  # 构建并发布到 /home/work/firmware/g7615-loader-full/loader.uImage
scripts/build-all.sh              # 全机型回归
```

也可进入机型树手工编译：

```bash
cd src/g7615 && make            # 产物 loader.uImage
cd src/g7615 && make clean
```

## 产物与门槛

- 产物：`src/<model>/loader.uImage`（uImage 封装裸机 standalone，load/entry `0x93000000`）。
- 镜像大小目标 `< 0x80000`（512KB），远小于 loader 槽（G7615 槽 0x1e0000 / 1920KB）。
- `build.sh` 必须打印 `image` 与 `sha256`；发布前对比 `/home/work/firmware/...` 下文件 SHA。
- `scripts/build-all.sh` 必须 `ALL MODELS OK`。

## 常见故障

| 现象 | 处理 |
|---|---|
| `make: aarch64-openwrt-linux-musl-gcc: No such file` | 工具链路径不对，设置 `LL_TOOLCHAIN=.../bin` |
| `unknown model` | `scripts/lib/models.sh` 未注册 |
| 镜像没更新 | 看 build 日志 `$TMPDIR/loader-build-<model>.log`；确认产物路径 `src/<model>/loader.uImage` |
| `arm-none-eabi` 之类误用 | 本框架只用 aarch64-openwrt-linux-musl-* |
