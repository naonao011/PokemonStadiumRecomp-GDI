# GDI（StretchDIBits）ソフトウェア描画版

RT64（D3D12/Vulkan）の代わりに、CPUでN64の描画命令を処理し、`StretchDIBits` で表示します。

## 確認状況（重要）
- 確認済み: 描画コアは合成したテスト描画で目視確認（Linux）。追加ファイルはMinGWでコンパイル確認。
- **未確認**: ROMがないためゲーム本体の生成・ビルド・起動は一度も行っていません。MSVC(clang-cl)でのビルドと、実機WindowsでのGDI表示も未確認です。

## 1. まず描画だけ確認する（ROM不要）
「x64 Native Tools Command Prompt for VS 2022」で `tools\gdi_demo\build.bat` を実行します。
回転する市松模様の板、半透明の矩形、左下の小さな画像が出れば正常です。

## 2. ゲームをビルドする
必要なもの:
- Visual Studio 2022（「C++によるデスクトップ開発」と「Windows用C++ Clangツール」）
- Git
- WSL（Ubuntu）。WSL内で次を実行:
  `sudo apt update && sudo apt install make git build-essential binutils-mips-linux-gnu python3 python3-pip python3-venv`
- 自分で吸い出した Pokemon Stadium（US v1.0）のROMを `baserom.z64` として、このフォルダに置く

`build_gdi.bat` を実行し、完了後に `build\PokemonStadiumRecomp.exe` を起動します。
フォルダは空白や日本語を含まない短いパス（例 `C:\dev\psr`）を推奨します。
失敗した場合は最初のエラー行を確認してください。

## 別のUbuntuでELFを作る場合
`ubuntu_build_elf.sh` と `baserom.z64` を同じフォルダに置き、`bash ubuntu_build_elf.sh` を実行します。
できた `pokestadium-us.elf` をWindows側の `build_gdi.bat` と同じフォルダに置いて、ビルドします（WSLは不要）。

## 元のソースからの変更
- `src/main/soft/soft_rdp.*` : F3DEX2 + RDP のソフトウェア実装（新規）
- `src/main/gdi_render_context.cpp` : GDI表示（新規）
- `src/main/gdi_stubs.cpp` : RT64・ランチャーの代替（新規）
- `CMakeLists.txt` : `PSR_RENDERER_GDI`（既定ON）を追加
- `src/main/main.cpp` : ランチャーを省略。公開ランタイムに無いスティック処理を追加
- `include/pokestadium_render.h` : RT64クラスの宣言を条件化

## 制限
- OpenGLを使う起動ランチャーは出ません。ROMは exe と同じフォルダの `baserom.z64` を読みます。
- 内部解像度はN64のままで、ウィンドウに4:3で拡大します。`PSR_GDI_SMOOTH=1` で補間拡大します。
- アンチエイリアス、ミップマップ、3点フィルタは省略しているため、実機と見た目が異なります。
- 実ゲームでの速度は未計測です。描画の欠けや色の誤りが出る可能性があります。

## 操作（キーボード）
X=A、Z=B、Enter=Start、Q=L、E=R、左Shift/Space=Z、矢印=十字キー、WASD=スティック、IJKL=Cボタン
