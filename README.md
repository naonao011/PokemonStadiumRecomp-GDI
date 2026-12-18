# PokemonStadiumRecomp ? GDI Software Renderer Edition

[English](#english) | [日本語](#日本語)

---

## English

A fork of [mstan/PokemonStadiumRecomp](https://github.com/mstan/PokemonStadiumRecomp)
(a static recompilation of *Pokemon Stadium*, US v1.0) that **replaces the RT64
GPU renderer with a CPU software renderer presented through Windows GDI
(`StretchDIBits`)**. No Direct3D, Vulkan or OpenGL is required.

This may allow
it to run on older PCs without Direct3D or Vulkan.

> **Status: experimental.** The renderer was checked with synthetic display lists
> and the project was built on Windows, but gameplay has had very little testing.
> A freeze during battles has been reported and is under investigation. Expect
> visual glitches, and performance has not been measured. Please open an issue
> with the console output if something breaks.

### What changed
- `src/main/soft/` ? a CPU implementation of the F3DEX2 display list and the RDP
  subset the game uses (vertex transform, lighting, clipping, textures, combiner,
  blender, depth buffer). It draws straight into the N64 framebuffer in RDRAM.
- `src/main/gdi_render_context.cpp` ? the `RendererContext` that runs it and
  presents the VI framebuffer with `StretchDIBits` (4:3, letterboxed).
- `src/main/gdi_stubs.cpp` ? stand-ins for the removed RT64 debug hooks and launcher.
- `CMakeLists.txt` ? new option `PSR_RENDERER_GDI` (default **ON**).
  `-DPSR_RENDERER_GDI=OFF` builds the original RT64 renderer.
- `build_gdi.bat` / `build_gdi.ps1` ? one-shot build script for Windows.
- `tools/gdi_demo/` ? a small program that tests the renderer without a ROM.

### Known limitations
- The OpenGL launcher is not used. The ROM is read from `baserom.z64` next to the executable.
- No coverage-based anti-aliasing, no mipmap LOD, bilinear instead of the N64 3-point filter,
  and 16-bit linear depth. Output differs from real hardware.
- Fixed internal resolution (N64 native), scaled to the window. Set `PSR_GDI_SMOOTH=1` for smoothed scaling.

### Build (Windows)
Requirements: Visual Studio 2022 (Desktop C++ and the Clang tools), Git, CMake/Ninja
(included with Visual Studio), WSL with Ubuntu, and **your own** *Pokemon Stadium*
(US v1.0) ROM.

1. In WSL: `sudo apt update && sudo apt install make git build-essential binutils-mips-linux-gnu python3 python3-pip python3-venv`
2. Clone this repository into a short path without spaces, e.g. `C:\dev\psr`.
3. Put the ROM next to `build_gdi.bat` as `baserom.z64` (MD5 `ed1378bc12115f71209a77844965ba50`).
4. Run `build_gdi.bat`. The first run downloads dependencies, builds the disassembly in WSL,
   recompiles the game and builds the executable. Later runs only rebuild changed sources
   (`build_gdi.bat -Full` forces every check).
5. Run `build\PokemonStadiumRecomp.exe`.

Details: [GDI_BUILD.md](GDI_BUILD.md). To check the renderer without a ROM, run
`tools\gdi_demo\build.bat` from a Visual Studio developer prompt.

### Controls (keyboard)
`X`=A, `Z`=B, `Enter`=Start, `Q`=L, `E`=R, `Left Shift`/`Space`=Z, arrows=D-pad,
`W A S D`=stick, `I J K L`=C buttons. Gamepad input uses the original code path and is untested here.

### Diagnostics
| Variable | Effect |
|---|---|
| `PSR_GDI_STATS=1` | print fps and render time every 2 seconds |
| `PSR_GDI_SMOOTH=1` | smoothed scaling |
| `PSR_AUDIO_DEVICE` | choose the audio device |

Unhandled display-list commands, display lists slower than 100 ms, and aborted display
lists are logged to the console.

### Legal
This repository contains **no ROM and no game assets**. You must provide your own legally
obtained copy. This project is not affiliated with or endorsed by Nintendo, Game Freak or The Pokemon Company.

The original project's README is kept as [docs/README.upstream.md](docs/README.upstream.md).

### License and credits
Distributed under the **GNU General Public License v3.0** ([COPYING](COPYING)), the same as the
upstream project. Components keep their own licenses: N64ModernRuntime (GPL-3.0), N64Recomp (MIT),
RT64 (MIT, still used when building with `PSR_RENDERER_GDI=OFF`).

Thanks to [mstan](https://github.com/mstan) for PokemonStadiumRecomp, the
[N64Recomp](https://github.com/N64Recomp/N64Recomp) and
[N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime) authors, and the
[pret/pokestadium](https://github.com/pret/pokestadium) decompilation team.

---

## 日本語

[mstan/PokemonStadiumRecomp](https://github.com/mstan/PokemonStadiumRecomp)
（ポケモンスタジアム US v1.0 の静的リコンパイル）のフォークで、
**GPU描画（RT64）を、CPUによるソフトウェア描画に置き換え、Windows GDI（`StretchDIBits`）で表示する**版です。
Direct3D、Vulkan、OpenGLは必要ありません。

> **状況：実験的です。** 描画部分は合成した描画命令で確認し、Windowsでビルドも通りましたが、
> ゲームの実プレイでの確認はほとんどできていません。バトル中のフリーズが報告されており、調査中です。
> 表示の乱れがある可能性があり、速度も未計測です。問題があれば、コンソールの出力を添えてIssueを立ててください。

### 変更点
- `src/main/soft/` ? F3DEX2の描画命令と、ゲームが使うRDP機能（頂点変換、ライティング、クリッピング、
  テクスチャ、カラーコンバイナ、ブレンダ、デプスバッファ）をCPUで実装。N64のフレームバッファ（RDRAM）へ直接描画します。
- `src/main/gdi_render_context.cpp` ? 上記を動かし、VIのフレームバッファを `StretchDIBits` で表示します（4:3、余白は黒）。
- `src/main/gdi_stubs.cpp` ? 取り除いたRT64のデバッグ機能とランチャーの代わり。
- `CMakeLists.txt` ? オプション `PSR_RENDERER_GDI`（既定は **ON**）。`-DPSR_RENDERER_GDI=OFF` で元のRT64版をビルドできます。
- `build_gdi.bat` / `build_gdi.ps1` ? Windows用の一括ビルドスクリプト。
- `tools/gdi_demo/` ? ROMなしで描画を確認する小さなプログラム。

### 制限
- OpenGLの起動ランチャーは使いません。ROMは、実行ファイルと同じフォルダの `baserom.z64` を読みます。
- カバレッジによるアンチエイリアス、ミップマップ、N64の3点フィルタは省略し、深度は16ビット線形です。実機とは見た目が異なります。
- 内部解像度はN64のままで、ウィンドウに合わせて拡大します。`PSR_GDI_SMOOTH=1` で補間拡大にできます。

### ビルド（Windows）
必要なもの：Visual Studio 2022（「C++によるデスクトップ開発」と「Clangツール」）、Git、
WSL（Ubuntu）、そして**自分で用意した**ポケモンスタジアム（US v1.0）のROM。CMakeとNinjaはVisual Studioに含まれます。

1. WSL内で次を実行します：
   `sudo apt update && sudo apt install make git build-essential binutils-mips-linux-gnu python3 python3-pip python3-venv`
2. このリポジトリを、空白や日本語を含まない短いパス（例 `C:\dev\psr`）にcloneします。
3. ROMを、`build_gdi.bat` と同じフォルダに `baserom.z64` として置きます（MD5 `ed1378bc12115f71209a77844965ba50`）。
4. `build_gdi.bat` を実行します。初回は、依存物の取得、WSLでの逆アセンブル結果のビルド、ゲームの再コンパイル、
   本体のビルドを行うので時間がかかります。2回目以降は、変更したソースだけをビルドします
   （すべての確認をやり直すには `build_gdi.bat -Full`）。
5. `build\PokemonStadiumRecomp.exe` を起動します。

詳細は [GDI_BUILD.md](GDI_BUILD.md) を参照してください。ROMなしで描画だけ確認するには、
Visual Studioの開発者向けプロンプトで `tools\gdi_demo\build.bat` を実行します。

### 操作（キーボード）
`X`=A、`Z`=B、`Enter`=Start、`Q`=L、`E`=R、`左Shift`/`Space`=Z、矢印=十字キー、
`W A S D`=スティック、`I J K L`=Cボタン。ゲームパッドは元のコードの入力処理を使いますが、この版では未確認です。

### 診断用の環境変数
| 変数 | 効果 |
|---|---|
| `PSR_GDI_STATS=1` | 2秒ごとにfpsと描画時間を表示 |
| `PSR_GDI_SMOOTH=1` | 補間つきで拡大 |
| `PSR_AUDIO_DEVICE` | 音声デバイスを指定 |

未対応の描画命令、100ミリ秒を超える描画、途中で打ち切った描画は、コンソールに表示されます。

### 権利について
このリポジトリには、**ROMもゲームのデータも含まれていません。** 正規に入手したものを各自で用意してください。
このプロジェクトは、任天堂、ゲームフリーク、株式会社ポケモンとは無関係です。

元プロジェクトのREADMEは [docs/README.upstream.md](docs/README.upstream.md) に残してあります。

### ライセンスと謝辞
元プロジェクトと同じ **GNU General Public License v3.0**（[COPYING](COPYING)）で配布します。
各コンポーネントは、それぞれのライセンスに従います：N64ModernRuntime（GPL-3.0）、N64Recomp（MIT）、
RT64（MIT。`PSR_RENDERER_GDI=OFF` でビルドしたときに使います）。

PokemonStadiumRecompを作った [mstan](https://github.com/mstan) さん、
[N64Recomp](https://github.com/N64Recomp/N64Recomp) と
[N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime) の作者のみなさん、
[pret/pokestadium](https://github.com/pret/pokestadium) の逆アセンブルに取り組むみなさんに感謝します。