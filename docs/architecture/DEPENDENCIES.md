# 配布対象プラットフォーム向け依存ライブラリーの根拠

## 目的と想定読者

この文書では、WindowsのMinGW、Android、iOS／iPadOSの各配布対象プラットフォーム向けにソースから構築する外部依存ライブラリーと、LinuxとmacOSで構成を絞って構築するFFmpegとMLTについて、LibrePaintで必要とする根拠を記録する。根拠の定まった依存ライブラリーだけを構築対象に含める。

Linuxの構築ホスト上で動作するビルドツール群はこの文書の対象から外す。構築ホスト側のツールはバイナリキャッシュにある標準パッケージをそのまま利用する方針であり、手元での構築を許可する例外は`nix/dependency-policy.json`の許可一覧で管理している。この方針の経緯は`docs/perf/DECISIONS.md`の2026-11-13の記録にある。

想定読者は、新しい依存ライブラリーを追加する開発者、`nixpkgs`を更新する担当者、ビルド時間や配布サイズを調査する担当者である。表の「根拠」列にはLibrePaintのソースツリー内で該当ライブラリーを参照している場所を記す。行番号は2026-11-13時点のルート`CMakeLists.txt`に基づくため、行がずれている場合は記載の識別子で検索する。

## 1. LibrePaintから直接要求する依存ライブラリー

ルートの`CMakeLists.txt`で`find_package`により検出しているライブラリーと、実行時に同梱する外部プログラムの一覧である。

| 依存ライブラリー | 用途 | 根拠 |
| --- | --- | --- |
| QtのCore、Gui、Widgets、Xml、Network、Svg、Test、Concurrent、Sql、Core5Compat、OpenGL、OpenGLWidgets、SvgWidgets、Quick、QuickWidgets | 画面描画とアプリケーション基盤 | `CMakeLists.txt`の556〜575行にある`KRITA_REQUIRED_QT_COMPONENTS`、723行のQt Quick検出、732行の`QuickWidget`検出に基づく。`nixpkgs`の`qtdeclarative`定義において`qtshadertools`と`qtlanguageserver`がビルド入力に指定されている。iPadOSではテキストツールとテキストプロパティドッカーで`qtdeclarative`を使うが、シェーダー変換は構築ホスト側の`qsb`で実行できるため対象側の`qtshadertools`構築を省いている |
| Qt Image Formats | TIFFのパターンの読み込み | `libs/application/ui/orchestration/KisApplication.cpp`の489行で、パターンのローダーに`image/tiff`を登録している。`KoPattern::loadFromDevice`ではQImageReaderで画像を読み、TIFFのプラグインはqtimageformatsに含まれる |
| KImageFormatsとKArchive | QImageReaderで読めるTGA、PSD、XCF、KRA、ORAなどの画像形式の追加 | 上流のKritaの公式の配布物に同梱されている。`nix/kimageformats.nix`では、LibrePaintが独自の読み込み機能で扱うAVIF、HEIF、JPEG XL、RAW、OpenEXRの依存を外して構築する。KRAとORAのプラグインはZIPの展開にKArchiveを使う。iPadOSではプラグインを静的にリンクし、ルートの`CMakeLists.txt`で`Q_IMPORT_PLUGIN`の登録を生成する |
| Fcitx5のQtのプラグイン | LinuxでのFcitx5の入力メソッドによる文字入力 | 上流のKritaのAppImageに`platforminputcontexts`のプラグインとして同梱されている。AppImageでは同梱したQtのプラグインだけが読まれるため、Fcitx5で日本語などを入力するにはこのプラグインの同梱が必要である |
| Qt Translations | Qtの標準のダイアログとボタンの翻訳 | `krita/main.cc`の`installQtTranslations`で`qt_`、`qtbase_`、`qtdeclarative_`のカタログを読む。カタログは全プラットフォームで共通のデータのため、各配布物に構築ホストの`qttranslations`を`nix/qt-translations.nix`から同梱する |
| AndroidのOpenSSL | Qt NetworkのHTTPSの通信と、Pythonの`ssl`と`hashlib` | Android版のQt NetworkでTLSを実装しているのはOpenSSLだけである。`libs/application/ui/update/KisManualUpdater.cpp`の更新の確認でHTTPSの要求を送る。`nix/android/openssl.nix`の静的ライブラリーをQt NetworkとPythonにリンクする |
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
| FFmpegの`ffmpeg`と`ffprobe`およびライブラリー | アニメーションの動画書き出しとMLTの動画読み込み。iPadOSではアプリが別の実行ファイルを起動できないため、AndroidとiPadOSの配布物では実行ファイルを省き、GIF・WebP・APNGの書き出しとOSで開けない動画の読み込みにライブラリーを直接リンクする | `libs/impex/animation/VideoExportOptionsDialog.cpp`のコーデック一覧、`libs/ui/animation/KisMLTProducerKrita.cpp`の`avformat`参照、`libs/impex/animation/KisLibavVideoDecoder.cpp`に基づく |

## 2. 直接依存ライブラリーの機能絞り込み

直接依存するライブラリーの既定構成にはLibrePaintで利用しない任意機能が多く含まれ、それらを有効のままにすると多数の間接依存が連鎖して構築される。未使用の機能を明示的に無効化し、不要な間接依存の構築を防ぐ。

| 直接依存ライブラリー | 有効にする機能 | 無効にする機能 | 構築を省ける間接依存 |
| --- | --- | --- | --- |
| FFmpeg | 3章のコーデックの許可リストの範囲で`VideoExportOptionsDialog.cpp`とMLTの`avformat`が使う符号化器のOpenH264、libtheora、libwebp、apng、gif、ならびに復号器のlibaom、dav1d、libopus、libvorbis、libogg、zlib、bzip2、lzma、iconv | 許可リストにないlibx264とlibx265、ネットワーク通信のgnutlsとlibssh、字幕描画のlibass系、OpenCL、Vulkan、Blu-ray、OpenMPT、rist、srt、zimg、soxr、speex、vidstab、xvid、lame、xml2、ffplay | gnutls、nettle、libssh、libbluray、libopenmpt、librist、srt、ocl-icd、opencl-headers、zimg、soxr、speex、vid.stab、xvidcore、lame、libxml2ほか |
| MLT | `KisMLTProducerKrita.cpp`の`avformat`、`KisPlaybackEngineMLT.cpp`の`sdl2_audio`・`volume`・`blank`・`null`を提供する`core`、`avformat`、`sdl2`モジュールと、音声のないアニメーションの再生で`KisPlaybackEngineMLT::setupProducer`が使う`count`の生成器を提供する`plus`モジュール | frei0r、jack、ladspa、lv2、rtaudio、rubberband、vid.stab、qt、sox、xml、kdenliveなどの他モジュール | libebur128、libsamplerate、rnnoise、rtaudio、rubberband、libdv、libexif、jack、serd、sord、lilv、lv2、gdk-pixbuf、Qtの追加モジュールほか |
| Poppler | PDFページの画像へのラスタライズ | NSSによる署名検証、curlによるURL取得、GPGME連携 | nss、nspr、curl、nghttp2、libssh2ほか |
| libheif | libaomとdav1dによるAVIFの符号化と復号 | rav1e、gdk-pixbufローダー、サンプルプログラム | Rustツールチェーンを要するrav1eとauditable-cargo |
| libjxl | JPEG XL画像の読み書き | プラグイン、コマンドラインツール、ベンチマーク、サンプル、テスト | gperftools、gtest、gdk-pixbuf |
| OpenColorIO | 色変換ライブラリー本体 | Pythonバインディングとコマンドラインツール | 対象側のpython3、pybind11、scikit-build-core |
| glib | なし | パッケージ全体の構築を行わない | glib、gettextの一部、libffi、pcre2、HarfBuzzのglib連携 |
| zug、lager、xsimd | ヘッダーオンリーライブラリー本体 | 同梱テスト | catch2、doctest、cereal |
| AndroidのPython 3 | 共有ライブラリーの`libpython`、標準ライブラリー、libffiによる`ctypes`、zlib、OpenSSLを静的にリンクした`ssl`と`hashlib`、SQLiteとbzip2を静的にリンクした`sqlite3`と`bz2` | `ensurepip`、試験のモジュール、`idlelib`、`tkinter`、`turtledemo`、実行ファイル | Tcl/Tk、ncurses、readline、xz、gdbm |
| AndroidのPyQt6 | QtCore、QtGui、QtWidgets、QtXmlのバインディング | ほかのQtモジュールのバインディング、`pyuic6`などのツール、Designerのプラグイン、QMLのプラグイン | 対象側のQtの追加モジュール |
| iPadOSのPython 3 | 拡張モジュールを含めて静的にリンクした`libpython`、標準ライブラリー、libffiによる`ctypes`、zlib、アプリと共有するexpat、SDKのSQLiteとbzip2 | `ensurepip`、試験のモジュール、`idlelib`、`tkinter`、`turtledemo`、実行ファイル、`ssl`と`_hashlib` | OpenSSL、Tcl/Tk、ncurses、readline、xz、gdbm |
| iPadOSのPyQt6 | 静的ライブラリーにしたQtCore、QtGui、QtWidgets、QtXmlのバインディング | ほかのQtモジュールのバインディング、`pyuic6`などのツール、Designerのプラグイン、QMLのプラグイン、iPadOSのQtにない`QProcess`のバインディング | 対象側のQtの追加モジュール |

## 3. FFmpegのコーデックの方針

LibrePaintの配布物に含めるFFmpegでは、openSUSEの法務の確認を経た[符号化器の一覧](https://build.opensuse.org/package/view_file/openSUSE:Factory/ffmpeg-8/enable_encoders)と[復号器の一覧](https://build.opensuse.org/package/view_file/openSUSE:Factory/ffmpeg-8/enable_decoders)にあるコーデックだけを有効にする。Kritaでは依存の構築定義`3rdparty/ext_ffmpeg/CMakeLists.txt`で同じ一覧に従っていたが、2024-09-18のコミットe902d4f541でこの定義が`krita-deps-management`へ移された。LibrePaintでNixの依存定義を作り直したときにこの方針が引き継がれず、v1.0.3とv1.1.0のデスクトップの配布物ではlibx264とlibx265が有効になっていた。対応の判断はIssue #141に記録している。

`nix/ffmpeg/codec-allowlist.json`には、プロファイルごとに有効にする符号化器と復号器を保存している。

| プロファイル | 対象 | 符号化器 | 復号器 |
| --- | --- | --- | --- |
| `desktop` | Linux、macOS、Windows | openSUSEの符号化器の一覧である。H.264はOpenH264で符号化する | openSUSEの復号器の一覧からMSS2を除いたものである。H.264の動画はOpenH264で復号し、HEVCの動画は読み込めない |
| `mobile` | Android、iPadOS | アプリ内の書き出しで使うrawvideo、GIF、WebP、APNGに限る。動画はOSの符号化器で書き出す | MLTで音声を読み込むAAC、ALAC、FLAC、MP3、Opus、Vorbis、PCMと、動画の読み込みでWebM、Matroska、AVIの映像を復号するVP8、VP9、libaomのAV1、MPEG-4 Part 2、H.263、Motion JPEGに限る。H.264の動画はOSの復号器で読み込み、HEVCの動画はデスクトップ版と同じく読み込めない |

デスクトップ版では、利用者が設定で指定した別の`ffmpeg`でも書き出しと読み込みを行える。その場合は、指定した`ffmpeg`で有効なコーデックを使える。

`nix/ffmpeg/policy.nix`では、許可リストからFFmpegのconfigureの引数を作り、configureの後に`libavcodec/codec_list.c`の有効なコーデックを許可リストと照合する。許可リストにないコーデックが有効になった場合は、FFmpegの構築が失敗する。デスクトップのFFmpegは`nix/ffmpeg/desktop.nix`で定義し、LinuxとmacOSのMLTは`nix/mlt-desktop.nix`でこのFFmpegにリンクする。デスクトップのFFmpegでは、H.264の書き出しに使うOpenH264の符号化器が無効になった場合も構築が失敗する。WindowsではMinGW向けの`ffmpeg_8`の上書きに同じ定義を適用し、AndroidとiPadOSのFFmpegには`mobile`のプロファイルを適用する。配布物の監査スクリプトでは、x264とXvidのライブラリーが配布物に含まれると失敗する。x265はKritaと同じくlibheifのHEIFの書き出しで使うため、監査の対象に含めない。

macOSの`h264_videotoolbox`のようなOSの符号化器は、openSUSEの一覧にないため有効にならない。

FFmpegのconfigureでは、復号器やハードウェアデコードの定義から別の復号器が連動して有効になる。MSS2の復号器を有効にすると一覧にないVC-1の復号器が有効になるため、MSS2は`desktop`の復号器の一覧から除いている。ハードウェアデコードはH.264などの復号器を有効にするため、`--disable-hwaccels`で無効にしている。

許可リストを更新するときは、openSUSE Factoryの最新のFFmpegパッケージにある`enable_encoders`と`enable_decoders`を取得し、`desktop`のプロファイルの一覧と`source`の取得日を差し替える。連動して一覧外の復号器が有効になる場合は、FFmpegの構築が照合で失敗するので、連動の原因になった復号器を一覧から除く。MSS2はopenSUSEの一覧にあるため、取得のたびに除く。

## 4. 削減の可否が未確認の依存ライブラリー

次の項目は現在の構築グラフに含まれているが、無効化して除外できるかをまだ検証していない。確認が済んだ項目から上の表へ移すか定義から外す。

| 依存ライブラリー | 引き込み元 | 確認事項 |
| --- | --- | --- |
| qtlanguageserver | qtdeclarative | `qtdeclarative`からQML言語サーバー機能を切り離して除外できるかを確かめる |
| vulkan-loader | sdl2-compat経由のsdl3 | `sdl2-compat`または`sdl3`でVulkan連携を無効化できるかを確かめる |
| libmng | Qtの画像形式プラグインを引き込むqtsvg | LibrePaintでMNG形式を扱わないことを確認した上でQt側の機能を無効化できるかを確かめる |
| python3.11系のビルド補助パッケージ約20個 | 対象側のPyQt6を構築するsip、pyqt-builder、setuptoolsなど | キャッシュから外れている原因を調べ、構築ホスト側の標準パッケージへ統一できるかを確かめる |

## 5. 依存定義を変更する手順

依存ライブラリーを追加するとき、または無効化していた機能を有効にするときは、先にこの文書の表へソースコード上の参照箇所または`nixpkgs`定義上の要求根拠を追記してからNix式を変更する。`scripts/platform/check-nix-deps.py`を実行すると構築ホスト側で手元構築になる派生物が`nix/dependency-policy.json`の許可一覧と照合される。対象プラットフォーム側の依存根拠はこの文書で管理する。

## 6. 外部バイナリキャッシュへ登録するパス

S3互換バケットなどの外部バイナリキャッシュへ登録する対象は、手元構築が必要な依存派生物のうちローカルのNixストアに存在する出力パスである。手元構築が必要な派生物は、`scripts/platform/check-nix-deps.py`で`small`、`target`、`host`に分類される派生物である。コミットのたびに変化するLibrePaint本体の出力`own`は登録対象から外す。`scripts/platform/check-nix-deps.py --print-paths`を実行すると登録対象の出力パスの一覧が表示される。

プラットフォームごとの依存を束ねる集約用の疑似派生物は設けない。過去にmacOSとiOSの依存を集約出力からたどった際にmacOS向けKDE FrameworksやiOSの生成ソースなど手元構築112件のうち41件が漏れたためである。

Nixのバイナリキャッシュ形式では、登録したパスが参照する推移的閉包も同じバケット上に存在する必要がある。`nix copy`を実行すると参照先を含む閉包全体が転送されるため、`cache.nixos.org`上に存在する下位パスも合わせて格納される。2026-11-15時点の測定では、5プラットフォーム分のzstd圧縮後の合計容量は約4.1GiBである。バケットへの書き込み認証情報を持つ端末から別の構築ホスト上の出力を転送する場合は、`nix copy --from ssh-ng://<構築ホスト>`を使って中継する。

## 7. Kritaの依存の構築定義との差

KritaのQt 6の構築では、依存ライブラリーを`krita-deps-management`の`transition.now/qt6`の枝の定義で構築している。この指定はKritaの`build-tools/ci-scripts/`にある各プラットフォームの構築定義にある。2026-12-23のコミットc0fbb5b00cの定義とLibrePaintのNixの定義を依存ごとに比べ、機能に影響する差を次の表に記録する。構築の手順だけに関わるパッチは表から外す。例は、インストール先の調整、Androidのgradleの設定、mesonへの移植である。

| 依存ライブラリー | Kritaの構築定義 | LibrePaintの扱い |
| --- | --- | --- |
| KSeExpr | 負の座標を符号なし整数へ変換する箇所を直すパッチを当てている。arm64では負の値が0に丸められ、x86_64では折り返されるため、`cellnoise`、`voronoi`、`hash`、`pick`の結果がアーキテクチャーで異なる | 同じパッチを`nix/patches/`に置き、macOS、Android、iPadOSの構築で当てる。LinuxとWindowsはx86_64だけを配布しており、修正後と同じ結果になるため、バイナリキャッシュのnixpkgsの構築を使う |
| MLT | `plus`と`vorbis`のモジュールを有効にしている。プラグインが見つからない場合のクラッシュを防ぐパッチを当てている | `plus`は2章のとおり有効にする。Vorbisの音声は`avformat`のモジュールでFFmpegの復号器を使って読むため、`vorbis`のモジュールは構築しない。クラッシュを防ぐパッチはAndroidとiPadOSで当てる。デスクトップでは、`KisPart::upgradeToPlaybackEngineMLT`で`KisPlaybackEngineMLT::isValid`を確かめる。MLTの`sdl2_audio`のconsumerか`count`の生成器を作れない場合は、QTimerで再生するエンジンに留まり、音声なしで再生する |
| KI18n | WindowsでUTF-8のパスをgettextへ渡すパッチ、環境変数`LANGUAGE`の文字列を終端するパッチ、カタログの探索先を変えるパッチを当てている | Windowsの実行ファイルのマニフェストでは符号ページをUTF-8に指定しているので、`QFile::encodeName`の結果がUTF-8になる。KI18n 6.31の`copyToLangArr`では`snprintf`で文字列を終端している。カタログの探索先は`krita/main.cc`の`KLocalizedString::addDomainLocaleDir`で登録する |
| Little CMS | 高速化プラグイン`fast_float`の8ビットの最適化を戻すパッチを当てている | Kritaの6.0.5の配布物とLibrePaintのどちらでも高速化プラグインを使っておらず、`KoConfig.h`の`HAVE_LCMS_FAST_FLOAT_PLUGIN`は未定義である |
| KConfig、KGuiAddons | D-BusとWaylandの連携を無効にしている | Linuxではバイナリキャッシュのnixpkgsの構築を使い、D-BusとWaylandの連携を有効のまま同梱する |
| Qt | 組み込みのMIMEの定義を外している。AndroidではAndroidのウィジェットスタイルを構築していない | Qtの組み込みの定義が使われるのは、`freedesktop.org.xml`が見つからない場合に限られる。LibrePaintでは`krita/data/mime-database`の定義をリソースの`:/qt-project.org/qmime/packages`に置くので、その定義が使われる。Androidのスタイルのプラグインは同梱されるが、Qt 6.12のAndroidの既定のスタイルはFusionで、Android版ではスタイルのメニューを作らない |
