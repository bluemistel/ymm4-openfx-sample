# YMM4 OpenFX サンプルプラグイン

ゆっくりムービーメーカー4 (YMM4) **4.55.0.0** で追加された OpenFX 対応の検証用サンプル。
1つのバンドルに3つのプラグインを収録し、YMM4が扱う3つの用途をそれぞれカバーする。

| プラグイン | OFXコンテキスト | YMM4での出現箇所 |
|---|---|---|
| YMM4 Sample Tint | Filter | 映像エフェクト → OpenFX |
| YMM4 Sample Checker | Generator | 図形 / 模様 → OpenFX |
| YMM4 Sample Wipe | Transition | 場面切り替え → OpenFX |

実装は [`src/ymm4_sample.cpp`](src/ymm4_sample.cpp) の1ファイルのみ。OFX Support ライブラリは使わず
C API を直接使っているので、依存はヘッダだけ。

## YMM4側の実装メモ

YMM4 4.55.0.1 の実バイナリを調べて分かったこと。公式ドキュメントには記載がない。

- ホスト実装は `YukkuriMovieMaker.Plugin.Community.dll` の
  `YukkuriMovieMaker.Plugin.Community.Effect.Video.OpenFx` 名前空間。
- スキャンは `Resources\bin\x64\ofx\YukkuriMovieMaker.OfxScanner.exe` という**別プロセス**が行う。
  不正なプラグインで本体を巻き込まないための分離と思われる。
- 設定は `user\setting\<version>\YukkuriMovieMaker.Plugin.Community.Effect.Video.OpenFx.OpenFxSettings.json`

  ```json
  {"Category":"VideoEffect","AdditionalPluginDirectories":[],"UseGpuRendering":true,"FavoritePluginIds":[]}
  ```

  設定画面には「標準のOpenFXフォルダー」の指定欄があり、既定値は
  **`C:\Program Files\Common Files\OFX\Plugins`**（OFX標準の場所）。検索はこの指定を基点に行われる。
  加えて `AdditionalPluginDirectories` で任意のフォルダを追加でき、
  設定画面から追加・削除・再スキャンができる。
- プラグイン側の `kOfxPropLabel` / `kOfxParamPropLabel` に日本語を入れると、
  YMM4のUIにそのまま日本語で表示される（UTF-8で埋め込むこと。MSVCなら `/utf-8`）。
- GPUレンダリングは OpenCL ⇔ D3D11 のバッファ共有で実装されている
  (`OfxOpenCLProgramSuite` / `IOfxD3D11InteropBackend` / `OpenClD3D11SharingKind`)。
  CUDA/Metal のプロパティは読むだけ。

### ホスト側のクラス構成

OpenFX対応は2つの名前空間に分かれている。

- `...Effect.Video.OpenFx` — 映像エフェクト・図形・模様。中核は `OfxEffectInstance`
  （`Render` / `RenderTransition` / `RenderGenerator` の3経路と、D3D11版の
  `TryRender*D3D11` を持つ）。
- `...Transition.OpenFx` — 場面切り替えアイテム。`OpenFxTransitionPlugin` /
  `OpenFxTransitionParameter` / `OpenFxTransitionSource` の3クラスで、
  YMM4ネイティブの場面切り替えプラグインと同じ
  `ITransitionPlugin` / `ITransitionParameter` / `ITransitionSource` を実装している
  （[公式サンプル](https://github.com/manju-summoner/YukkuriMovieMaker4PluginSamples/tree/master/YMM4SamplePlugin/Transition)と同じ構造）。
  つまりOFXプラグインはこのラッパー越しに駆動される。
  `EasingType` / `EasingMode` を持つので、進行度にはYMM4側のイージングが適用されてから
  `Transition` パラメータとして渡される。

`OfxEffectInstance` には `parameterVersion` / `changedParams` / `NotifyChangedParams` があり、
パラメータ変更はプラグインに伝播される。一方 `OpenFxTransitionSource` 側には
`failedAttemptValues` / `attemptCount` / `isRenderUnsafe` / `ApplyPassthrough` があり、
**レンダに失敗したプラグインは再試行が抑制され、入力のパススルーに切り替わる**。

### YMM4が送ってくるアクション（実測）

場面切り替えアイテムに適用した場合、1フレームの描画ごとに以下が繰り返される。

```
OfxImageEffectActionGetRegionOfDefinition
OfxImageEffectActionIsIdentity
OfxImageEffectActionBeginSequenceRender
OfxImageEffectActionRender
OfxImageEffectActionEndSequenceRender
```

パラメータを操作すると `OfxActionBeginInstanceChanged` / `OfxActionInstanceChanged` /
`OfxActionEndInstanceChanged` が送られ、直後に再レンダされる。
`OfxActionDescribe` は起動時に全プラグイン分が呼ばれ、
`OfxImageEffectActionDescribeInContext` は実際に使うプラグインの分だけ呼ばれる。

`renderScale` は preview でも `(1.0, 1.0)`、pixel aspect ratio も `1.0`、
レンダウィンドウは画面全体（タイル分割されない）だった。

### ハマった点: Transition パラメータは自前で define する

Transition コンテキストでは、進行度を渡す `"Transition"` という double パラメータの
**定義はプラグイン側の義務**。値を書き込むのはホストで、プラグインは読むだけ、
UIにも出ない — という性質から「ホストが勝手に用意するもの」と誤解しやすいが、
`describeInContext` で define しないとホストが値をセットする先が無く、
`paramGetHandle` が失敗して進行度が常に 0 になる。
結果として「切り替えは起きているように見えるがパラメータが何も効かない」状態になる
（進行度0なので常に SourceFrom が出力されるだけ）。

公式サンプル `Support/Plugins/Transition/crossFade.cpp` にも
「describeするだけで他には何もしない」と明記されている。

### 「非対応」と判定される条件

設定画面のプラグイン一覧で非対応と表示される理由は5種類ある
(`OpenFxSettingsUnsupported*` リソース)。自作時はこれを全て回避する必要がある。

| 判定 | 条件 | 本サンプルでの対応 |
|---|---|---|
| UnsupportedFloatDepth | `kOfxBitDepthFloat` を宣言していない | `kOfxImageEffectPropSupportedPixelDepths` に float を設定 |
| UnsupportedGpuOnly | CPUレンダリングができない | `kOfxImageEffectPropCPURenderSupported` = `"true"` |
| UnsupportedNoContext | Filter/Generator/Transition のいずれも無い | 各プラグインが1つずつ宣言 |
| UnsupportedSingleInstance | `kOfxImageEffectPluginPropSingleInstance` が 1 | 明示的に 0 |
| UnsupportedTemporal | 前後フレームを参照する | `kOfxImageEffectPropTemporalClipAccess` = 0 |

該当箇所は `describeCommon()` にまとめてコメント付きで書いてある。

## ビルド

必要なもの:

- Visual Studio 2022 (Build Tools でも可) +「C++ によるデスクトップ開発」ワークロード
- CMake 3.21 以上と Ninja（どちらも上記ワークロードの「C++ CMake ツール」に同梱）

まず OpenFX ヘッダを取得する（リポジトリには含まれない）:

```bat
git clone --depth 1 --branch OFX_Release_1.5.1 https://github.com/AcademySoftwareFoundation/openfx.git external/openfx
```

ビルド:

```bat
build.bat
```

`build/bundle/ymm4-sample.ofx.bundle/` に OFX 仕様通りのバンドルができる。

`build.bat` は vswhere で Visual Studio を探し、同梱の CMake + **Ninja** を使う。
`-G "Visual Studio 17 2022"` でも構わないが、レジストリ登録されていないプレビュー版の
Windows SDK が入っている環境では MSBuild がそれを掴んで `MSB8037` で configure に失敗する
ことがある。Ninja なら `vcvars64.bat` が設定したSDKをそのまま使うのでこの問題が起きない。

```
ymm4-sample.ofx.bundle/
  Contents/
    Info.plist
    Win64/
      ymm4-sample.ofx
```

## インストール

OFX標準の検索先である `C:\Program Files\Common Files\OFX\Plugins` に置く
（管理者権限のあるコンソールから実行すること）:

```bat
cmake --install build
```

管理者権限を使いたくない場合は、任意のフォルダに置いて
YMM4の「ファイル → 設定 → OpenFX」でそのフォルダを追加し、再スキャンする。
`OFX_PLUGIN_DIR` を configure 時に指定すればインストール先を変えられる:

```bat
cmake -S . -B build -G Ninja -DOFX_PLUGIN_DIR=D:/my-ofx-plugins
```

インストール後、YMM4を再起動するか設定画面で再スキャンすると一覧に出る。

## 動作確認

ホスト無しでロードできるかだけ確かめたい場合は、OFXバンドルを直接 `LoadLibrary` して
`OfxGetNumberOfPlugins` / `OfxGetPlugin` を叩けばよい。YMM4のスキャナが最初にやることと同じ。
`tools/probe.py` がそれをやる:

```bash
python tools/probe.py build/bundle
```

## 診断ログ

ホストが実際に何を渡してきているかを確認したいとき用に、環境変数
`YMM4_OFX_SAMPLE_LOG` にファイルパスを設定すると、受け取ったアクション名と、
Wipe のレンダごとのパラメータ値・renderScale・レンダウィンドウ・RoD を追記する。
未設定なら何も書かない。

環境変数はYMM4のプロセスに渡す必要があるので、設定してからYMM4を起動する:

```bat
set YMM4_OFX_SAMPLE_LOG=%TEMP%\ymm4_ofx_sample.log
```

```bat
start "" "C:\path\to\YukkuriMovieMaker.exe"
```

出力例:

```
[Wipe] action OfxImageEffectActionRender
wipe time=15.00 progress=0.4200 angle=100.00 softness=1.0000 scale=(1.000,1.000) par=1.000 window=(0,0,1109,1348) outBounds=(0,0,1109,1348) rodPixels=(0.0,0.0,1109.0,1348.0) hasFrom=1 hasTo=1
```

## 既存の無料OFXプラグインを試す

自作せずにYMM4のOpenFX対応を試したいだけなら、以下が入手しやすい。

**OpenFX公式サンプル**（BSD-3-Clause、約1MB）— 仕様準拠の最小サンプル群で、
ホスト側の挙動確認に向く。[リリースページ](https://github.com/AcademySoftwareFoundation/openfx/releases)
の `openfx_plugins-windows-no-cuda-*.tar.gz` を展開し、中の `*.ofx.bundle` を
`C:\Program Files\Common Files\OFX\Plugins` に置くだけ。

**openfx-misc / CImg / G'MIC** — Blur、Grade、Transform など実用的なエフェクトが
数百種類あるが、単体配布されていないので [Natron](https://github.com/NatronGitHub/Natron/releases)
のWindows版zipから取り出す必要がある。取り出し先は
`Natron-<version>-Windows-x86_64/Plugins/OFX/Natron/` の各 `*.ofx.bundle`。
ライセンスはそれぞれ GPL-2.0（Misc / CImg）と CeCILL（GMIC）なので、
再配布ではなく各自で取得すること。

> **注意**: Natron由来のバンドルは MinGW ビルドで `libstdc++-6.dll` や
> `libgcc_s_seh-1.dll` などに依存している。バンドルだけコピーすると
> `LoadLibrary` がエラー126で失敗する。Natron本体の `bin` フォルダから
> 依存DLLを**推移的に**解決してバンドル内の `Contents/Win64` に入れる必要がある
> （GMICは libcurl → openssl / brotli / libssh2 まで辿って17個必要だった）。
> 依存関係の調査には `tools/imports.py` が使える:
>
> ```bash
> python tools/imports.py "Misc.ofx.bundle/Contents/Win64/*.ofx"
> ```

## ライセンス

このサンプルは MIT License（[LICENSE](LICENSE)）。
OpenFX ヘッダ (`external/openfx`) は BSD-3-Clause で、このリポジトリには含まれない
（`.gitignore` 対象。上記のビルド手順で各自 clone する）。
