# 配布対象プラットフォーム向け依存ライブラリーの根拠

## 目的と想定読者

この文書では、WindowsのMinGW、Android、iOS／iPadOSの各配布対象プラットフォーム向けにソースから構築する外部依存ライブラリーについて、LibrePaintで必要とする根拠を記録する。根拠の定まった依存ライブラリーだけを構築対象に含める。

Linuxの構築ホスト上で動作するビルドツール群はこの文書の対象から外す。構築ホスト側のツールはバイナリキャッシュにある標準パッケージをそのまま利用する方針であり、手元での構築を許可する例外は`nix/dependency-policy.json`の許可一覧で管理している。この方針の経緯は`docs/perf/DECISIONS.md`の2026-11-13の記録にある。

想定読者は、新しい依存ライブラリーを追加する開発者、`nixpkgs`を更新する担当者、ビルド時間や配布サイズを調査する担当者である。表の「根拠」列にはLibrePaintのソースツリー内で該当ライブラリーを参照している場所を記す。行番号は2026-11-13時点のルート`CMakeLists.txt`に基づくため、行がずれている場合は記載の識別子で検索する。

## 1. LibrePaintから直接要求する依存ライブラリー

ルートの`CMakeLists.txt`で`find_package`により検出しているライブラリーと、実行時に同梱する外部プログラムの一覧である。

| 依存ライブラリー | 用途 | 根拠 |
| --- | --- | --- |
| QtのCore、Gui、Widgets、Xml、Network、Svg、Test、Concurrent、Sql、Core5Compat、OpenGL、OpenGLWidgets、SvgWidgets、Quick、QuickWidgets | 画面描画とアプリケーション基盤 | `CMakeLists.txt`の556〜575行にある`KRITA_REQUIRED_QT_COMPONENTS`、723行のQt Quick検出、732行の`QuickWidget`検出に基づく。`nixpkgs`の`qtdeclarative`定義において`qtshadertools`と`qtlanguageserver`がビルド入力に指定されている。iPadOSではテキストツールとテキストプロパティドッカーで`qtdeclarative`を使うが、シェーダー変換は構築ホスト側の`qsb`で実行できるため対象側の`qtshadertools`構築を省いている |
| KDE FrameworksのConfig、WidgetsAddons、Completion、CoreAddons、GuiAddons、I18n、ItemViews | 設定管理、入力補完、多言語翻訳、一覧表示 | `CMakeLists.txt`の544行における`KF6`検出に基づく。`kcodecs`は`kcompletion`の依存入力として含まれる |
| extra-cmake-modules | KDE向けのCMake補助モジュール | `CMakeLists.txt`の466行における`ECM`検出に基づく |
| Boost 1.69以上 | 数値計算とコンテナー | `CMakeLists.txt`の1137行に基づく |
| Immer、Zug、Lager | 永続データ構造と単方向の状態管理 | `CMakeLists.txt`の1157〜1159行に基づく |
| GSL | 変形ツールのハンドルによる拡大縮小、ベジェ曲線計算、多角形グラデーションの数値計算 | `CMakeLists.txt`の1164行、`libs/global/kis_algebra_2d.cpp`、`libs/global/KisBezierUtils.cpp`、`libs/image/kis_polygonal_gradient_shape_strategy.cpp`、`plugins/tools/tool_transform2/kis_free_transform_strategy_gsl_helpers.cpp`に基づく |
| Eigen3 | 行列演算 | `CMakeLists.txt`の1387行に基づく |
| LCMS2 | ICCプロファイルによる色管理 | `CMakeLists.txt`の1404行に基づく |
| OpenColorIO | OCIO設定による表示の色管理 | `CMakeLists.txt`の1293行に基づく |
| FFTW3 | 畳み込み演算とG'MICプラグインの高速フーリエ変換 | `CMakeLists.txt`の1281行と`libs/image/kis_convolution_worker_fft.h`に基づく |
| APNG対応版libpng、libjpeg-turbo、libtiff、giflib、libwebp、OpenEXR、OpenJPEG、libheif、libjxl、libkdcraw経由のlibraw | 各画像形式の読み書き | `CMakeLists.txt`の1124、1230、1240、1216、1253、1179、1210、1267、1260、1274、1575行に基づく |
| zlib | データ圧縮と展開 | `CMakeLists.txt`の1202行に基づく |
| exiv2 | 画像メタデータの読み書き | `CMakeLists.txt`の1399行に基づく |
| Qt6向けPoppler | PDFの読み込み | `CMakeLists.txt`の1490行に基づく |
| QuaZip | KRAおよびORAコンテナーのZIP読み書き | `CMakeLists.txt`の1563行に基づく |
| KSeExpr | 数式ベースの塗りつぶし生成フィルター | `CMakeLists.txt`の1190、1192行に基づく |
| libmypaint | MyPaintブラシエンジン | `CMakeLists.txt`の1366行に基づく |
| xsimd | SIMDベクトル演算 | `CMakeLists.txt`の1442行に基づく |
| FreeType、HarfBuzz、Fontconfig、expat、libunibreak | 文字のラスタライズ、字形配置、フォント探索、改行位置の計算 | `CMakeLists.txt`の1595、1607、1622、1631、1640行に基づく |
| fribidi | 同梱のraqmから呼び出す双方向文字列の配置 | `3rdparty_vendor/raqm/CMakeLists.txt`に基づく |
| MLT 7 | アニメーション再生基盤。iPadOSでは`nix/ios/patches/mlt-static-modules.patch`によりモジュールを静的登録する | `CMakeLists.txt`の1353行に基づく |
| sdl2-compatによるSDL2 | MLTの`sdl2_audio`を通じた音声出力 | `CMakeLists.txt`の1358行と`libs/ui/animation/KisPlaybackEngineMLT.cpp`の232行に基づく |
| Python 3、PyQt6、PyQt6-sip、sip | Pythonプラグインの実行基盤 | `CMakeLists.txt`の1315〜1339行に基づく |
| FFmpegの`ffmpeg`と`ffprobe`およびライブラリー | アニメーションの動画書き出しとMLTの動画読み込み。AndroidとiPadOSでは外部プロセスを起動できないため実行ファイルを省き、GIF・WebP・APNGの書き出しにライブラリーを直接リンクする | `libs/impex/animation/VideoExportOptionsDialog.cpp`のコーデック一覧と`libs/ui/animation/KisMLTProducerKrita.cpp`の`avformat`参照に基づく |

## 2. 直接依存ライブラリーの機能絞り込み

直接依存するライブラリーの既定構成にはLibrePaintで利用しない任意機能が多く含まれ、それらを有効のままにすると多数の間接依存が連鎖して構築される。未使用の機能を明示的に無効化し、不要な間接依存の構築を防ぐ。

| 直接依存ライブラリー | 有効にする機能 | 無効にする機能 | 構築を省ける間接依存 |
| --- | --- | --- | --- |
| FFmpeg | `VideoExportOptionsDialog.cpp`とMLTの`avformat`で使う符号化器のlibx264、libx265、libtheora、libwebp、apng、gif、ならびに復号器のlibaom、dav1d、libopus、libvorbis、libogg、zlib、bzip2、lzma、iconv | ネットワーク通信のgnutlsとlibssh、字幕描画のlibass系、OpenCL、Vulkan、Blu-ray、OpenMPT、rist、srt、zimg、soxr、speex、vidstab、xvid、lame、xml2、ffplay | gnutls、nettle、libssh、libbluray、libopenmpt、librist、srt、ocl-icd、opencl-headers、zimg、soxr、speex、vid.stab、xvidcore、lame、libxml2ほか |
| MLT | `KisMLTProducerKrita.cpp`の`avformat`と`count`、`KisPlaybackEngineMLT.cpp`の`sdl2_audio`・`volume`・`blank`・`null`を提供する`core`、`avformat`、`sdl2`モジュール | frei0r、jack、ladspa、lv2、rtaudio、rubberband、vid.stab、qt、sox、xml、kdenliveなどの他モジュール | libebur128、libsamplerate、rnnoise、rtaudio、rubberband、libdv、libexif、jack、serd、sord、lilv、lv2、gdk-pixbuf、Qtの追加モジュールほか |
| Poppler | PDFページの画像へのラスタライズ | NSSによる署名検証、curlによるURL取得、GPGME連携 | nss、nspr、curl、nghttp2、libssh2ほか |
| libheif | libaomとdav1dによるAVIFの符号化と復号 | rav1e、gdk-pixbufローダー、サンプルプログラム | Rustツールチェーンを要するrav1eとauditable-cargo |
| libjxl | JPEG XL画像の読み書き | プラグイン、コマンドラインツール、ベンチマーク、サンプル、テスト | gperftools、gtest、gdk-pixbuf |
| OpenColorIO | 色変換ライブラリー本体 | Pythonバインディングとコマンドラインツール | 対象側のpython3、pybind11、scikit-build-core |
| glib | なし | パッケージ全体の構築を行わない | glib、gettextの一部、libffi、pcre2、HarfBuzzのglib連携 |
| zug、lager、xsimd | ヘッダーオンリーライブラリー本体 | 同梱テスト | catch2、doctest、cereal |

## 3. 削減の可否が未確認の依存ライブラリー

次の項目は現在の構築グラフに含まれているが、無効化して除外できるかをまだ検証していない。確認が済んだ項目から上の表へ移すか定義から外す。

| 依存ライブラリー | 引き込み元 | 確認事項 |
| --- | --- | --- |
| qtlanguageserver | qtdeclarative | `qtdeclarative`からQML言語サーバー機能を切り離して除外できるかを確かめる |
| vulkan-loader | sdl2-compat経由のsdl3 | `sdl2-compat`または`sdl3`でVulkan連携を無効化できるかを確かめる |
| libmng | Qtの画像形式プラグインを引き込むqtsvg | LibrePaintでMNG形式を扱わないことを確認した上でQt側の機能を無効化できるかを確かめる |
| python3.11系のビルド補助パッケージ約20個 | 対象側のPyQt6を構築するsip、pyqt-builder、setuptoolsなど | キャッシュから外れている原因を調べ、構築ホスト側の標準パッケージへ統一できるかを確かめる |

## 4. 依存定義を変更する手順

依存ライブラリーを追加するとき、または無効化していた機能を有効にするときは、先にこの文書の表へソースコード上の参照箇所または`nixpkgs`定義上の要求根拠を追記してからNix式を変更する。`scripts/platform/check-nix-deps.py`ではバージョンの整合性と構築ホスト側の手元構築件数を機械的に検査し、対象プラットフォーム側の依存根拠はこの文書で管理する。

## 5. 手元構築が必要な依存ライブラリーのサイズ集計

バイナリキャッシュに存在せずソースから手元で構築している派生物では、出力の合計サイズを集計できる。キャッシュ外の依存を削減する作業の効果を、派生物の件数と容量の両面から比較するために用いる。

集計には次のコマンドを実行する。

```sh
python3 scripts/platform/report-build-sizes.py
```

`--platform`で単一のプラットフォームに絞り、`--top`で容量上位の表示件数を変更できる。`--graph-dir`と`--cache-snapshot`を指定した場合は、`scripts/platform/check-nix-deps.py`と同じ形式の保存済みグラフおよびキャッシュ照会結果が読み込まれる。macOSとiOSの集計はmacOS上で実行し、Linux、Windows、Androidの集計はLinux上で実行する。出力サイズは実行環境の`/nix/store`にビルド済みパスが存在する場合に算出される。

集計値はキャッシュに存在しない派生物のNARサイズの合計である。区分は依存検査と同じ`own`、`small`、`target`、`host`の4種類を使う。LibrePaint本体の出力である`own`は依存の合計から分けて別行に表示し、依存の合計には`small`、`target`、`host`の合算値を出す。未構築の派生物はサイズ不明の件数としてのみ数え、推定値での補完は行わない。

## 6. 外部バイナリキャッシュへ登録するパスの抽出

S3互換バケットなどの外部バイナリキャッシュへ登録する対象は、手元構築が必要な依存派生物のうちローカルのNixストアに存在する出力パスである。コミットのたびに変化するLibrePaint本体の出力`own`は登録対象から外す。登録対象のストアパス一覧は次のコマンドで1行1パスのファイルへ書き出す。

```sh
python3 scripts/platform/report-build-sizes.py --platform windows --paths-file windows-paths.txt
```

プラットフォームごとの依存を束ねる集約用の疑似派生物は設けない。過去にmacOSとiOSの依存を集約出力からたどった際にmacOS向けKDE FrameworksやiOSの生成ソースなど手元構築112件のうち41件が漏れたためである。依存検査と同じ派生物グラフからパス一覧を直接抽出し、検査対象とキャッシュ登録対象を一致させている。

Nixのバイナリキャッシュ形式では、登録したパスが参照する推移的閉包も同じバケット上に存在する必要がある。`nix copy`を実行すると参照先を含む閉包全体が転送されるため、`cache.nixos.org`上に存在する下位パスも合わせて格納される。2026-11-15時点の測定では、5プラットフォーム分のzstd圧縮後の合計容量は約4.1GiBである。バケットへの書き込み認証情報を持つ端末から別の構築ホスト上の出力を転送する場合は、`nix copy --from ssh-ng://<構築ホスト>`を使って中継する。
