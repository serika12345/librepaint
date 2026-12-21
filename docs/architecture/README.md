# LibrePaintアーキテクチャガイド

## 目的

この文書は、変更内容から調査箇所を絞り込み、LibrePaintの主要な設計境界と実行経路を把握するための案内書である。設計判断の基準となるモジュールの責務、処理経路、主要な識別子をまとめている。

個別の作業目的、前提、完了条件、検証結果は[GitHub Issues](https://github.com/serika12345/librepaint/issues)で管理し、着手順と進行状態は[GitHub Projects](https://github.com/users/serika12345/projects/2)で管理する。日常のビルド・検証コマンドと保守手順は[LibrePaint開発マニュアル](DEVELOPMENT.md)で定める。

この文書では次の疑問に答える。

- 変更を共通コード、プラグイン、OS別の統合層、配布定義のどこに配置するか。
- アプリケーションの起動、ブラシ描画、ファイル入出力がどの境界を通るか。
- CMakeターゲット、実行時プラグイン、Nix派生物がそれぞれ何を単位としているか。
- コード調査で最初に開くファイルと、次にたどる識別子は何か。

掲載している図は責務の区分と主要な実行経路を表す。実際のリンク境界は各ディレクトリーの`CMakeLists.txt`を正本とする。

## 全体構造

![LibrePaintのコードアーキテクチャ](code-architecture.svg)

図の編集元は[code-architecture.d2](code-architecture.d2)である。

### パッケージ境界

[パッケージ境界方針](package-boundaries.json)には責務の区分、各責務の中核CMakeターゲット、責務間で許可する直接リンクの向きだけを定義している。各ターゲットは単一の責務に属し、許可されたリンク方向は有向非巡回グラフをなす。

| 責務ID | 中核ターゲット | 扱う範囲 |
| --- | --- | --- |
| `application-configuration` | `kritaapplication` | 設定値、スナップ方針、OSとのファイル受け渡し |
| `application-orchestration` | `krita`、`kritaapplicationui` | 起動処理、OSライフサイクル、メインウィンドウ、ワークスペース |
| `canvas-presentation` | `kritabasicflakes`、`kritacanvas`、`kritaflake`、`kritaworkspacepresentation` | 座標変換、キャンバス表示、ベクター図形、ワークスペース表示 |
| `document-lifecycle` | `kritadocument`、`kritadocumentfiles`、`kritadocumentui` | 文書の生存期間、変更状態、保存と復旧、取り消し履歴、文書画面 |
| `import-export` | `kritaimpex`、`kritaimpexui` | ファイル形式の選択、事前検証、文書入出力、結果の通知 |
| `input-interpretation` | `kritainput`、`kritainputui` | ポインター、キーボード、タッチ、ペンタブレット、ショートカット照合 |
| `painting-rendering` | `kritacolor`、`kritaimage`、`kritalibbrush`、`kritapainting`、`kritapaintingmetadata`、`kritapaintingundo`、`kritapigment` | 色空間、ブラシ、画像ツリー、投影合成、ストローク実行、メタデータ |
| `plugin-infrastructure` | `kritaplugin` | プラグインメタデータの探索、ファクトリーおよびサービス種別の登録 |
| `resource-management` | `kritaresources`、`kritaresourcestorage`、`kritaresourceui` | リソースの保存、検索、タグ管理、選択画面 |
| `tool-invocation` | `kritatools`、`kritatoolsui` | ツールの操作状態、描画設定画面、キャンバス操作の呼び出し |

`scripts/architecture/check_package_boundaries.py`では`verify-quick`の一部としてターゲット所属の一意性、参照整合性、許可方向の非循環性を検査する。各プラットフォームの`build-incremental <platform> configure`では構築ディレクトリーにCMake File APIのクエリーを配置し、構成完了直後の応答から中核ターゲットの実在、実際の直接リンク方向、全製品ターゲットの非循環性を検査する。実際のCMake構成を正本とし、生成されたターゲット一覧ファイルはリポジトリで追跡しない。

### 公開ヘッダーとプラグイン登録

`scripts/architecture/check_public_contracts.py`では製品ソースコードとプラグイン登録JSONを静的に検査する。所属パッケージの外からインクルードされるヘッダーには、対応するCMakeターゲットのエクスポートマクロまたは公開ヘッダー指定が必要である。

各製品プラグインは登録マクロと同階層のJSONファイルを1対1で持ち、一意なIDと既知のサービス種別を1つ宣言する。検査スクリプトで登録マクロ、JSONファイル、ID、サービス種別の整合性を確認し、CMake構成に基づく依存検査でリンク方向を確認する。

`libs/global/KoID.h`では識別子と表示名の組を値型として定義し、遅延翻訳の保持実装は`libs/global/KoID.cpp`へ隔離している。`KLocalizedString`や翻訳関数を使う呼び出し側では`<klocalizedstring.h>`を直接インクルードする。この分離により、`KoID.h`からBoost optional、`KisLazyStorage`、翻訳ヘッダーが呼び出し側へ伝播するのを防いでいる。

### 責務別のディレクトリーと名前空間

各責務はディレクトリー、新規公開APIのC++名前空間、主CMakeターゲットと次のとおり対応する。既存の公開クラスや関数は確立済みのAPIおよびABI名を維持し、新しく追加する公開APIには表の名前空間を用いる。

| 責務 | ディレクトリー | 新規APIの名前空間 | 主ターゲット |
| --- | --- | --- | --- |
| プラグイン基盤 | `libs/koplugin` | `Krita::Plugin` | `kritaplugin` |
| リソース管理 | `libs/resources` | `Krita::Resources` | `kritaresources` |
| 描画 | `libs/painting` | `Krita::Painting` | `kritapainting` |
| 入出力 | `libs/impex` | `Krita::ImportExport` | `kritaimpex` |
| キャンバス表示 | `libs/canvas` | `Krita::Canvas` | `kritacanvas` |
| 文書管理 | `libs/document` | `Krita::Document` | `kritadocument` |
| ツール呼び出し | `libs/tools` | `Krita::Tools` | `kritatools` |
| 入力解釈 | `libs/input` | `Krita::Input` | `kritainput` |
| アプリケーション設定 | `libs/application` | `Krita::ApplicationConfiguration` | `kritaapplication` |
| アプリケーション調整 | `libs/application/ui` | `Krita::Application` | `kritaapplicationui` |

`libs/ui/tool`の公開ヘッダーは画面表示、入力、ストローク生成、描画実行をつなぐ層であり、`kritaapplicationui`に含まれる。ツールの操作ロジックと設定値は`libs/tools`に置き、設定画面は`libs/tools/ui`に置く。`kritaapplicationui`で生成する`KRITAUI_EXPORT`マクロおよび`kritaui`基底名は既存ABIとの互換性のために維持している。

### ストレージと描画ストローク

`libs/resources/storage`の`kritaresourcestorage`ではZIPおよびディレクトリー形式のコンテナー入出力を扱い、`libs/serialization/xml`の`kritaxmlserialization`ではXML名前空間と逐次書き出しを扱う。前者はQt Core、KConfig、QuaZipに依存し、後者はQt Coreのみに依存するため、いずれも上位のアプリケーション層から独立している。`libs/resources/ui`ではリソース選択とタグ画面を扱い、`libs/tools/ui`では描画設定画面を扱う。

`libs/painting/strokes`ではストローク実行、`libs/painting/undo`では画像とキャンバスの取り消し処理、`libs/painting/metadata`では画像メタデータを扱う。画像層から参照される`kritapaintingundo`と`kritapaintingmetadata`を、画像層を参照する`kritapainting`から分離することで依存方向を一方向に保っている。描画時点のリソース設定を固定するスナップショットは`libs/resources`の読み取りインターフェースを利用する。

幾何図形の描画は`libs/painting/kis_figure_painting_stroke.{h,cpp}`の`KisFigurePaintingStroke`でまとめ、ストロークの開始、ジョブ投入、完了、取り消しを一貫して管理する。ドラッグ中に変形する図形は同一ストロークの一時デバイス上で前回の図形を消去して描き直し、更新要求によってキャンバスへ反映する。直接描画モードのブラシプリセットではキャンバスの画素を直接書き換えるため、一時デバイスの差し替えは行わずツール側の輪郭表示を用いる。線のスタイルと塗り設定は`KisFigurePaintingOptions.h`で定義し、列挙順序とスクリプト用スタイル名の対応を維持する。スポイトによる色採取は`libs/painting/KisColorSamplerStroke.{h,cpp}`で実行し、採取ジョブの後に完了ジョブとストローク終了を並べて最終採取色を1回だけ確定通知する。

### 入出力と文書管理

`libs/impex`の`kritaimpex`ではファイル形式の探索、MIME型の選択、入出力結果の分類、書き出し前検査、変換フィルター基底クラスを扱う。`libs/impex/ui`では文書変換の進行管理、利用者への確認と警告、クリップボード連携、入出力ダイアログを扱い、`libs/impex/animation`では動画書き出し設定を扱う。これらの画面連携は`kritaimpexui`に集約される。

[文書パッケージの責務境界](document-package-boundaries.md)の定めに従い、文書のセッション状態は`libs/document/session`の`kritadocument`に置き、公開依存をQt Coreのみに絞っている。`kritadocumentfiles`では文書ファイル、バックアップ、自動保存ファイル、復旧ファイルを扱い、`kritadocumentui`ではダイアログ、状態表示、文書情報エディター、取り消し履歴との接続を扱う。形式変換と画面表示で共有するメタデータは`libs/impex/metadata`に置く。`KisDocument`では文書全体のライフサイクル、タイマー、シグナル通知、`KisImage`の保持、保存と復旧の実行を統括する。

| 状態クラス | 維持する契約 |
| --- | --- |
| `Krita::Document::Identity` | 表示用パスと実ファイルパスを独立して保持する。同一パスの再設定では変更通知を出さず、保存用スナップショットへ識別状態を複製する |
| `Krita::Document::ModificationState` | 変更済み状態の再設定でも保存中および自動保存後の追加変更を記録する。未変更への遷移時に取り消し不能フラグを消去し、保存用スナップショットでは進行中の保存状態を初期化する |
| `Krita::Document::AutoSaveState` | 自動保存の開始・終了と連続失敗回数を管理する。3回連続で失敗した後の試行では複製保存経路へ切り替え、通常間隔へ復帰した時点で失敗履歴を消去する |
| `Krita::Document::RecoveryAutoSaveState` | 未処理の要求を1回だけ完了させる。保存開始から戻る前の完了通知は開始結果が確定するまで保留し、先行するバックグラウンド保存の保存先を復旧要求へ引き継ぐ |
| `Krita::Document::RecoveryStatus` | 復旧状態が変化したときに限り通知を発行する。保存用スナップショットは通常の文書状態から開始する |

文書UIからは必要な下位クラスを直接参照する。履歴との接続は所有権を持たない参照として同一スレッド上の同期通知を保つ。復旧候補は値オブジェクトとして画面へ渡し、保存先の検査、候補の探索、利用可否の判定、削除は`libs/document/files`で処理する。

文書UIおよび入出力の共有ライブラリーは責務別のCMakeオブジェクトターゲットを束ねて構築する。契約テストでは検証対象のオブジェクトターゲットを直接リンクし、画像インスタンスを要する寸法検査や書き出し前分類のテストにだけ画像層をリンクする。テストターゲットと依存先の対応は各ディレクトリーの`tests/CMakeLists.txt`で定義する。

### キャンバス表示

`libs/canvas`の`kritacanvas`では座標変換、表示状態、表示用タイル片、投影更新情報、拡大縮小済み投影フレームを管理する。座標変換クラスは生成時に取り込んだ幾何パラメーターを値として保持するため、元画像が解放された後でも変換結果を計算できる。

呼び出し側からは更新領域の寸法、ディスプレイプロファイル、変換モード、画素補間フィルターを渡す。`libs/ui/canvas/kis_qpainter_projection_factory.*`で画面設定と画像投影の実装を結び、`libs/ui/opengl/kis_opengl_update_info.*`でOpenGL表示用の更新データを組み立てる。表示用投影は変更領域を通知し、空の更新が届いた場合は直前の有効フレームをそのまま保つ。

表示色の設定値、Qtの画面色空間との対応、画素および画像の色変換、表示フィルターのインターフェースは`libs/canvas/color`に置く。`libs/ui/canvas/kis_display_color_converter.*`において選択中のノード、設定変更シグナル、前景色、画面パレットと色変換本体を接続する。

`libs/canvas/animation`と`libs/canvas/tiles`ではアニメーションのフレーム範囲、差分キャッシュ、ディスク書き出し、タイル転送バッファを扱う。`libs/ui/animation`では現在の画像と再生状態、キャッシュ生成タイミングを調整し、`libs/ui/animation/cache`ではOpenGL更新データとキャッシュデータを相互変換する。タイル転送用のメモリー領域は`kis_tile_data_pool.{h,cpp}`で確保・返却し、`kis_tile_data_buffer.h`でメモリー領域、画素サイズ、共有プールを一組で管理する。

### ツール操作と入力解釈

`libs/tools`の`kritatools`ではツールの操作状態と描画入力値の算出を扱う。キャンバス操作の抽象インターフェースは`libs/canvas/KisToolCanvas.h`で定義し、依存の向きはツールからキャンバスへの一方向とする。`libs/ui/tool`では座標変換、編集可否の通知、ブラシ輪郭表示、設定ウィジェットと画像・キャンバスの接続を担う。

| 配置先 | 担う処理 |
| --- | --- |
| `libs/tools/kis_tool_paint_interaction.{h,cpp}` | ポインター追跡、ブラシ直径・回転のドラッグ変更、輪郭の状態管理と生成 |
| `libs/tools/kis_rectangle_interaction.{h,cpp}` | 矩形の縦横比制約、修飾キー判定、ドラッグ座標、回転、正方形化、平行移動、中心基準の拡大 |
| `libs/tools/kis_outline_interaction.{h,cpp}` | 自由選択などの点列記録、継続入力、直前点の取り消し、確定と中断 |
| `libs/tools/kis_polyline_interaction.{h,cpp}` | 折れ線の点列記録、ドラッグ区間、閉路判定、直前点の取り消し、確定と中断 |
| `libs/tools/kis_quick_shape.{h,cpp}` | 自由描画の点列保持、500msの静止判定、図形の選択、正則形状への切り替え、終点追従と拡大縮小・回転 |
| `libs/tools/kis_quick_shape_fit.{h,cpp}` | 角の検出、多角形および円弧の当てはめ、長方形と正多角形の生成 |
| `libs/tools/KisFingerHoldDetector.{h,cpp}` | 図形編集中のタッチ接触面積に基づく指と手のひらの判別 |
| `libs/ui/canvas/KisQuickShapeTouchSource.{h,cpp,mm}`、`QuickShapeTouchOverlay.java` | 図形編集中にOSから指の接触を取得するAndroidの透明オーバーレイウィンドウとiPadOSのジェスチャ認識器 |
| `libs/ui/tool/KisQuickShapePreview.{h,cpp}` | 図形編集中のブラシ描画画像およびブラシ見本の保持、変形追従表示、変更前後の再描画矩形の算出 |
| `libs/tools/kis_painting_information_builder.{h,cpp}` | 筆圧カーブ、速度、傾き、イベント時刻、キャンバス状態からの描画入力値の組み立て |
| `libs/tools/kis_speed_smoother.{h,cpp}` | ポインター移動速度の平滑化 |
| `libs/tools/kis_stabilized_events_sampler.{h,cpp}`、`KisStabilizerDelayedPaintHelper.{h,cpp}` | 手ぶれ補正時の実時間サンプリングと遅延描画キュー |
| `libs/tools/ui` | 選択モード設定、ツール設定ポップアップ、矩形制約ウィジェットと設定変更通知 |
| `libs/flake/KoBasicShapeFactory.{h,cpp}` | 登録済み図形ファクトリーによる図形生成と、未登録時の同境界パス図形へのフォールバック |

画面設定値は`libs/ui/tool/kis_painting_information_builder_config_p.h`から値として渡し、座標変換と自由描画ツールへの接続は`kis_painting_information_builder_adapters.{h,cpp}`で担う。操作結果と設定の保存・復元は`TestToolCoreContract`および`TestToolSettingsUiContract`で検証する。

クイックシェイプ機能では、`quickShapeSupported()`が真を返すフリーハンドブラシで描線末尾を500ms静止させた場合に、`KisToolFreehand`で元のストロークを取り消して図形編集モードへ移行する。エアブラシやマルチブラシでは元の描画を継続し、設定`useQuickShape`で機能自体を無効化できる。移行時には予測線を消去し、描線に沿って等間隔に抽出した点列へ直線、円弧、折れ線、楕円、三角形、四角形、五角形以上の多角形を当てはめ、輪郭との平均距離が最小の図形を選ぶ。誤差が許容範囲を超える点列は元の手描き線のまま残す。始点と終点の距離が図形寸法の25%以内であれば多角形を閉じ、四角形のすべての角が直角から15度以内であれば長方形に整え、画像軸からの傾きが5度以内であれば軸に揃える。

図形編集中のペン移動では、直線は始点を固定してペン位置を終点とし、楕円と多角形は中心を固定、円弧と折れ線は始点を固定してホールド開始位置からの距離比で拡大縮小、角度差で回転させる。モバイルでの指の接触中またはデスクトップでのShiftキー押下中だけ正則形状へ切り替わり、離すと元の当てはめ形状と編集角度へ戻る。正則形状では楕円が真円、四角形が正方形、多角形が正多角形、円弧が真円弧になり、辺や弦の角度は15度刻みに制限される。正則形状のままペンを離すとその形状で確定する。

接触開始時の長径が閾値を超えるタッチは手のひらとして無視し、編集中の指タッチはキャンバスのパン・ズームへ流さない。Androidではペン接触中のウィンドウに対する指タッチがOSに破棄されるため、Android 15以降では図形編集中だけ透明なオーバーレイウィンドウを重ねて指の接触を受け取り、ペン離脱時に新規タッチの受付を即座に閉じて後続のペン入力をキャンバスへ戻す。このオーバーレイを使えないAndroid 14以前では確定後に`KisQuickShapeSwitchButton`を4秒間表示し、タップ時に直前の図形を取り消して正則形状と元の形状を同じ乱数種で描き直すことで履歴を1件に保つ。このボタンは環境変数`LIBREPAINT_QUICK_SHAPE_BUTTON=1`で他環境でも確認できる。iPadOSではQt経由のタッチイベントに接触面積が含まれないため、図形編集中だけ`UIWindow`に受動的なジェスチャ認識器を登録して接触半径を読み取る。

図形編集中のプレビュー表示では、既定で実際のブラシを用いて図形輪郭をバックグラウンド描画し、描画完了までの変形操作は直近の描画済み画像を相似変換で追従表示して完成のたびに差し替える。このときスタンプ配置、乱数、向き、紙質テクスチャーを図形座標に固定し、拡大縮小倍率が1.5倍または1/1.5倍を超えた時点で再配置することで質感のちらつきを防ぐ。一般設定の項目では、最初に作成した単一画像を相似変換し続ける軽量表示や、`createPreviewSample`で生成した小さなブラシ見本を輪郭帯に沿って写す近似表示へ切り替えられる。いずれの表示方式でも編集中は文書の画素と取り消し履歴を変更せず、ペン離脱時に最終パスを文書へ描画して1回分の取り消し履歴にまとめる。文書への書き込みが完了するまでプレビュー表示を維持し、世代番号によって古い非同期結果を破棄する。

レイヤーツリーの変更命令は`libs/image/commands`に置く。`kis_node_commands_adapter.*`では対象画像を弱参照で保持し、ノードの追加、移動、削除、属性変更を取り消し可能なコマンドとして生成する。`kis_node_operation_batch.*`では連続操作を単一の履歴項目へ束ね、復元用の選択ノードを呼び出し側から値として受け取る。`kis_node_group_operations.*`ではグループ化と解除を担い、`KisNodeManager`では画面切り替え時の画像再接続、編集可否、ノード選択、画面更新をつなぐ。ミラー処理の範囲、フレーム、並列ジョブ、履歴登録は`KisMirrorProcessingVisitor::applyToNodes()`で構成する。

`libs/input`の`kritainput`ではショートカット照合、単発およびストローク入力、タッチ操作、ネイティブジェスチャの判定を扱う。正規化済みの入力から`KisInputAction`へ命令を送り、`KisInputManager`内部の委譲クラスから画面アクションへ接続する。入力プロファイルの保存値は`kis_input_profile.*`と`kis_shortcut_configuration.*`で扱い、合成マウスイベントなどの抑止判定は`KisInputEventSuppressor`で行う。

`libs/input/ui`の`kritainputui`ではQtイベントフィルター、入力設定画面、診断表示、OS別の入力統合を扱う。macOS、Linux、Android、Windowsでは共有ライブラリー、iOSでは静的ライブラリーとして構築する。ストローク実行中に追加のタッチ点が届いた場合は、描画用としては抑止されるスタイラス使用中の指タッチも含めて使用中のツールへ座標を通知し、クイックシェイプなどのツール側で解釈させる。入力機器の識別値とQtデバイス種別の変換は`libs/flake/KoInputDevice.{h,cpp}`に置く。

### アプリケーション調整と画面接続

`libs/application`の`kritaapplication`では設定値、スナップ方針、OSとのファイル受け渡しを扱い、`libs/application/ui`の`kritaapplicationui`では起動とウィンドウ・ワークスペース管理を扱う。`libs/ui/CMakeLists.txt`において画面関連ソース、生成UI、OS別実装を`kritaapplicationui`へまとめ、テンプレートの明示的インスタンス化エクスポートは`kritaui_export_instance.h`で定義する。

アプリケーション層と各機能モジュールの主な接続箇所は次のとおりである。

| ファイル | 担う接続 |
| --- | --- |
| `libs/ui/dialogs/KisDlgPreferencesNotifications.cpp` | 環境設定ダイアログ確定時の変更通知 |
| `libs/ui/nodes/KisNodeManagerImageState.cpp` | ノード一覧表示、選択変更、選択中ノードとマスクの状態同期 |
| `libs/ui/document/KisDocumentImageState.cpp` | 画像名、アニメーション範囲とフレームレート、投影待機、メモリー統計 |
| `libs/impex/animation/KisAnimationRenderingOptions.cpp` | アニメーション書き出し設定 |
| `libs/ui/canvas/KisCanvasImageState.cpp` | キャンバスへの画像シグナル接続と表示初期化 |
| `libs/ui/canvas/KisCanvasColorDrop.cpp` | キャンバスへの色ドロップによる塗りつぶしストローク起動 |
| `libs/ui/document/KisImageManagerDrop.cpp` | 画像ファイル、URL、参照画像のドロップ取り込み |
| `libs/ui/canvas/kis_canvas_resource_provider.{h,cpp}` | キャンバスリソースの初期化と組み込み描画リソースの登録 |
| `libs/ui/canvas/KisDisplayConfig.{h,cpp}` | 表示色管理設定の初期化 |
| `libs/ui/animation/kis_animation_cache_populator.{h,cpp}` | 開いている文書画像の監視とアニメーションキャッシュ生成通知 |

状態接続を変更する際は、画像とノードの共有所有権、進捗表示の参照生存期間、画像シグナルとリソースの初期化順序、ノード通知の直接接続、複製前のジョブ完了待機と読み取りバリアロックを維持する。

主要ディレクトリーの区分を次にまとめる。

- `krita/`には実行ファイルの入口、アプリケーション資産、OSライフサイクルとの橋渡しを置く。機能本体は`libs/`と`plugins/`に置く。
- `libs/input`の`kritainput`と`kritainputui`で入力イベント列の解釈、Qt接続、設定画面、OS別入力統合をまとめる。
- `libs/application/ui`の`kritaapplicationui`でアプリケーション、メインウィンドウ、文書画面、キャンバス画面、ツール共通基盤をまとめる。
- `libs/impex`の`kritaimpex`と`kritaimpexui`でファイル形式の契約、文書入出力、利用者への通知をまとめる。
- `libs/image`の`kritaimage`でレイヤーツリー、ペイントデバイス、画素タイル、ストロークキュー、投影更新を扱う。
- `plugins/`の各プラグインからツール、ブラシエンジン、フィルター、ドッカー、ファイル形式を各レジストリーへ登録する。

## 主要な設計境界

### プロセス入口と初期化順序

macOS、Linux、Android、iOSでは[krita/main.cc](../../krita/main.cc)の`main`がプロセスの入口となる。Windowsでは[krita/windows_stub_main.cpp](../../krita/windows_stub_main.cpp)の軽量な実行ファイルから共有ライブラリー側の`krita_main`を呼び出す構造になっており、`krita_main`の本体は他OSと同じく`main.cc`にある。

MSVC環境向けには[winquirks/unistd.h](../../winquirks/unistd.h)でPOSIX形式のプロセス・ユーザー・標準ストリーム識別子、`readlink()`、`sleep()`をWindows CRTおよびWin32 APIへ橋渡ししており、[winquirks/tests](../../winquirks/tests)でMSVCバイナリーとして検証する。

Androidでは[libs/global/KisAndroidCrashHandler.cpp](../../libs/global/KisAndroidCrashHandler.cpp)の`handler_init()`で致命的シグナル用の代替スタックとハンドラーを登録する。クラッシュ時には`unwindstack`でスタックフレームを採取し、アプリデータ領域の`kritacrashlog.txt`へ書き出してから元のシグナル動作へ戻す。この経路は[KisAndroidCrashHandlerContractTest.cpp](../../libs/global/tests/KisAndroidCrashHandlerContractTest.cpp)によりARM64実機の子プロセス上で検証する。

`KisApplication::start()`では次の順序でアプリケーションを初期化する。

1. グローバルなファクトリーと設定を読み込む。
2. リソース種別を登録する。
3. プラグインを読み込み、各レジストリーへファクトリーを登録する。
4. リソースデータベースと同梱リソースバンドルを初期化する。
5. `KisPart`、セッション、`KisMainWindow`を生成する。
6. 自動保存の復旧確認と起動引数で渡された文書の読み込みを行う。

iOSのライフサイクル通知、メモリー警告、Apple Pencilのダブルタップは`krita/KisIOS*.mm`から`main.cc`へ橋渡しする。Apple Pencilの`UIPencilInteraction`や予測タッチの認識器はUIKitの`UIWindow`へ登録し、ウィンドウの可視化、キーウィンドウ化、フォアグラウンド復帰のタイミングで再登録する。モバイル向けのタッチ操作パネルは[plugins/extensions/iostouchui](../../plugins/extensions/iostouchui)に分離しており、キャンバスのみ表示モードでは右側に名前付きのブラシ縦一覧、上部バー直下の安全領域右側に色選択パネルを配置し、ブラシ・レイヤー・色のパネルを排他的に1つずつ開く。画面回転やキャンバス寸法変更時にはパネル位置を再計算する。

Androidでも同じ`iostouchui`プラグインを組み込む。Androidではネイティブ子ウィンドウのキャンバス面が同一ウィンドウ内のQtウィジェットを覆うため、操作パネルを`KisCanvasOverlay`の独立ウィンドウとして重ねて表示し、キャンバスを閉じた際はメインウィンドウへ戻して次のキャンバスで再利用する。

マルチタッチのジェスチャ割り当ては入力プロファイルで管理する。3本指の往復こすり操作と下スワイプは`KisTouchStrokeRecognizer`で検出し、指が離れた時点で`KisShortcutMatcher`からアクションを実行する。レイヤー一覧のタッチジェスチャは`KisLayerTouchGesture`でイベントを監視し、通常のスクロールと行選択はQtがタッチから合成するマウスイベントに委ねる。

### 文書と画像モデル

`KisDocument`では文書の識別情報と変更状態の公開API、シグナル通知、自動保存、ファイル読み書き、`KisImage`の差し替えを統括する。識別情報は`Krita::Document::Identity`、変更状態は`Krita::Document::ModificationState`で保持する。`KisImage`では次の要素を管理する。

- `KisNode`を基底クラスとするレイヤーとマスクの階層ツリー
- `KisPaintDevice`および`libs/image/tiles3/`の画素タイル管理
- レイヤー合成結果である投影デバイス
- `KisUpdateScheduler`と`KisStrokesQueue`による非同期更新およびストローク実行キュー
- 取り消し可能なストローク履歴と画像変更シグナル

レベル補正のパラメーターとルックアップテーブル生成は`libs/image/KisLevelsCurve.{h,cpp}`に分離しており、`kritaimagelevelscurveobjects`として単独でコンパイルできる。`KisLevelsCurveContractTest`では製品共有ライブラリー全体をリンクせずに恒等変換、入出力点とガンマ補間、値のコピーと等値比較、転送テーブル、文字列表現を検証する。

画像データとレイヤー構造だけで完結する処理は`libs/image`に配置し、ファイルパス、ダイアログ、ウィンドウと連携する処理は`libs/ui`または`libs/document/ui`に配置する。

### 色チャンネル情報

1画素内の各チャンネルの名前、バイトオフセット、表示順、数値型、バイト幅、表示値域、UI表示色は`libs/pigment/KoChannelInfo.h`で値として保持する。`KoChannelInfoContractTest`ではQtのみをリンクした最小構成で数値型からのサイズ・値域導出、メモリ順と表示順の対応、バイト位置比較を検証する。

### プラグインとレジストリー

プラグインは同梱JSONメタデータのサービス種別、ID、対応MIME型によって識別され、プラグインのコンストラクターから対応するレジストリーへファクトリーを登録する。[KoJsonTrader.cpp](../../libs/koplugin/KoJsonTrader.cpp)で候補プラグインを列挙し、[KoPluginLoader.cpp](../../libs/koplugin/KoPluginLoader.cpp)で重複バージョンの排除と無効化設定を適用する。

デスクトップ環境とAndroidでは`lib/kritaplugins`などから共有モジュールを動的に読み込む。iOSでは`kis_add_library`マクロによって`MODULE`ターゲットを静的ライブラリーへ変換し、`krita_ios_target_static_plugins`で最終実行ファイルへリンクする。iOSに組み込むプラグインの正本は[initial-plugin-profile.json](../../packaging/ios/manifests/initial-plugin-profile.json)である。CMake構成時にファクトリーシンボル名をターゲットごとに一意化し、生成された登録コードから各ファクトリーとQtリソース初期化関数を直接参照し、リンカーのデッドコード除去後も登録処理とメタデータJSONが保持されるようにしている。最終バイナリーに含まれるリソース初期化・解放シンボルの一覧は`audit-static-dependency-resources.py`によって静的リソースマニフェストの`final_binary`と照合し、除外対象モジュールのシンボル混入がないことも合わせて検査する。

プラグインやアクションを追加する際は、C++実装クラスとあわせて次の識別子を一組で確認する。

- 同じディレクトリーの`CMakeLists.txt`におけるターゲット名
- `K_PLUGIN_FACTORY_WITH_JSON`から参照するJSONファイル名
- JSON内の`Id`、`X-KDE-ServiceTypes`、対応MIME型
- アクションIDおよび`*.action`・`krita5.xmlgui`の定義
- iOSビルドへ含める場合の[initial-plugin-profile.json](../../packaging/ios/manifests/initial-plugin-profile.json)への登録

### Qtリソースとインストール資産

[krita/krita.qrc](../../krita/krita.qrc)は既定の`kritarc`と`krita5.xmlgui`を埋め込む最小のQtリソース定義であり、アプリケーション全体のQtリソース一覧は[krita/CMakeLists.txt](../../krita/CMakeLists.txt)の`krita_QRCS`に列挙されている。アイコン、GLSLシェーダー、カーソル画像、スプラッシュ画像、初期プリセット類はそこから実行ファイルへ組み込まれる。

`install(FILES|DIRECTORY ...)`でファイルシステム上へ配置する資産はQtリソースとは別経路で読み込まれる。`krita/data`、`pics`、`po`、プラグインJSON、リソースバンドルを変更するときは、実行時の参照方法が`:`または`qrc:`で始まるQtリソースパスか、`KisBuildChannel`や`KoResourcePaths`が探すインストール先ファイルパスかを先に確認する。

iOSに同梱するデータ資産と静的依存リソースのライセンス境界は[iOS非コード資産の境界文書](../ios/non-code-assets.md)で定める。ライセンス目録JSONは`packaging/ios/manifests/`に置き、アプリに同梱する帰属表示文書は`packaging/ios/notices/`に置く。

### モバイル環境の共通化とOS境界

描画、文書管理、ファイル形式変換、ブラシ、ツール、ドッカーの本体ロジックは全OS共通のモジュールに置く。AndroidのActivity・JNI層とiOSのUIKit通知ハンドラーは、OS固有のイベントを共通のアプリケーション操作へ橋渡しする薄い層にとどめる。ファイル選択ではAndroidのコンテンツURIとiOSのセキュリティスコープ付きURLそれぞれの権限と寿命を管理し、Apple PencilやSペンの補助ボタン操作も各OSの受信層から共通アクションへ接続する。

iOSの「ファイル」アプリ連携による保存では、アプリの一時領域で書き出しを完了させてから選択先ファイル自身のハンドルへ内容を転送する。外部ストレージプロバイダーが親ディレクトリーへの新規ファイル作成権限を与えない場合でも、選択されたファイルへの書き込み権限だけで保存を完結させるためである。バックアップと自動保存はアプリ内の復旧領域へ書き込み、外部への転送が失敗した場合は完成済みの一時ファイルと診断パスを保持する。

iOSのタイルメモリー予算は既定値を物理RAMの25%かつ上限1GiBとし、手動設定の上限を物理RAMの37.5%かつ上限1.5GiBとしている。UIKitのメモリー警告を受けた際はタイルキャッシュとピックスマップキャッシュを解放する。入力イベント配送中に発生したノードやUIの変更通知はキュー接続でイベント配送完了後へ送り、塗りつぶしレイヤーの編集ダイアログは非同期表示として入れ子のイベントループによる再入を避けている。

キャンバスのみ表示モードではタブバーと枠を隠した最大化表示へ切り替え、解除時に元のウィンドウ属性とタブ表示を復元する。素早い内向きピンチ操作ではキャンバスを最も近い90度単位の角度へ揃え、上部ツールバー下の表示領域に収まるよう回転・拡大率・中心座標を補間アニメーションで移動させる。通常のピンチズームと回転は連続操作として扱い、補間中に新しいタッチが始まった場合はアニメーションを即座に中断する。

## 実行時の主要経路

![描画とファイル入出力の実行経路](runtime-paths.svg)

図の編集元は[runtime-paths.d2](runtime-paths.d2)である。

### 描画

フリーハンド描画の標準的な処理経路は次の6段階で構成される。

1. Qtのポインター、タブレット、タッチイベントを`KisInputManager`で受け取り、ショートカット照合を通じて入力アクションへ振り分ける。
2. `KisToolInvocationAction`と`KoToolManager`を通じて現在選択中のツールへイベントを渡す。
3. `KisToolFreehand`と`KisToolFreehandHelper`において座標、筆圧、傾き、プリセット設定から`FreehandStrokeStrategy`の描画ジョブを生成する。
4. `KisImage`の`startStroke`、`addJob`、`endStroke`から`KisUpdateScheduler`と`KisStrokesQueue`へジョブを投入する。
5. 選択中の`KisPaintOp`で`KisPaintDevice`の画素タイルを更新する。
6. 変更されたdirty領域から投影合成がスケジュールされ、完了後に`KisCanvas2`へ表示更新が通知される。

入力の取りこぼしや誤判定は段階1〜2のイベント受信・照合から調べ、描線の見た目やスタンプ生成の不具合は段階5の`KisPaintOp`から調べ、並列実行・取り消し・画面更新の不具合は段階4・6のストローク戦略とスケジューラーから調べる。

各段階の振る舞いは次の契約テストで検証する。

| 段階 | 担当モジュールと主な分岐 | 観測する状態と不変条件 | 主な契約テスト |
| --- | --- | --- | --- |
| 入力受信と照合 | `libs/input`と`libs/input/ui`で扱い、マウス、タブレット、タッチ、ネイティブジェスチャ、合成マウスイベント抑止へ分岐する | 入力列、選択されたアクション、開始・継続・終了・取り消し、フォーカス喪失後の状態を観測し、1つの物理入力列から有効な命令列が1つだけ生成され終了後に照合状態が残らないことを確かめる | `TestInputShortcutMatcher`、`TestInputEventSuppressor` |
| ツール呼び出しと描画入力値 | `libs/tools`と`libs/ui/tool`で扱い、平滑化なし、基本平滑化、加重平滑化、手ぶれ補正、遅延描画、クイックシェイプへ分岐する | 座標、筆圧、傾き、回転、速度、時刻、入力順序、確定と取り消しを観測し、正規化済みの入力値と順序がストローク生成まで保たれることを確かめる | `TestToolCoreContract`、`KisStabilizedEventsSamplerTest`、`KisQuickShapeContractTest` |
| ストローク実行 | `libs/painting/strokes`と`libs/image`のストロークキューで扱い、開始、ジョブ追加、終了、取り消し、Undo、Redo、非同期更新へ分岐する | ジョブ実行順、Undoコマンド、キュー完了状態、`KisImage::isIdle()`と`hasUpdatesRunning()`を観測し、終了後に全ジョブが完了し取り消しとUndoで開始前の状態へ戻ることを確かめる | `FreehandStrokeContractTest`、`kis_strokes_queue_test` |
| ブラシ画素生成 | `plugins/paintops`、`libs/brush`、`libs/painting`で扱い、プリセット、PaintOp、合成モード、スタンプ間隔、筆圧・速度・乱数センサーへ分岐する | ペイントデバイスの画素、変更矩形、乱数源を観測し、固定入力と同一設定から比較許容範囲内で同一の画素が生成されることを確かめる | `FreehandStrokeContractTest`、各PaintOpのテスト |
| タイル更新と投影 | `libs/image`で扱い、dirty領域、更新スケジューラー、レイヤー合成、投影更新へ分岐する | レイヤー画素、投影画素、更新通知、キュー完了を観測し、待機完了後の投影画素が確定したレイヤー合成結果と一致することを確かめる | `FreehandStrokeContractTest`、`kis_update_scheduler_test`、`kis_projection_test` |
| キャンバス転送と表示 | `libs/canvas`と`libs/ui/canvas`で扱い、拡大率、回転、鏡像表示、色変換、CPUおよびOpenGL表示へ分岐する | 投影キャッシュ、更新矩形、座標変換、表示色、直前の有効フレームを観測し、変更領域が表示座標へ正しく写像され空の更新では直前の有効フレームが保たれることを確かめる | `kis_prescaled_projection_contract_test`、`kis_coordinates_converter_test`、`kis_display_color_transform_test` |

PaintOpの実行コアは`plugins/paintops/libpaintop`の`kritapaintopruntime`として、既定ピクセルブラシの実行コアは`plugins/paintops/defaultpaintops`の`kritapixelbrush`として設定UIから切り離してビルドできる。製品用の`kritalibpaintop`共有ライブラリーと`kritadefaultpaintops`プラグインはこれらのオブジェクトを集約して既存の公開ABIとプラグイン登録を維持する。UIを持たない設定基底クラスの`KisPaintopPropertiesBase`は`libs/image/brushengine`に置き、設定値の直列化と曲線変換を担う`libs/image/kis_properties_configuration.cc`は`kritaimagepropertiesconfigurationobjects`として`kritaimage`と設定契約テストの双方から直接リンクする。

フリーハンド描画の画素一致契約は[FreehandStrokeContractTest.cpp](../../libs/ui/tests/FreehandStrokeContractTest.cpp)で定義している。共通の基準条件は、sRGB 8ビットの500×500画素キャンバス、単一ペイントレイヤー、直径300・比率1・間隔0.1で筆圧による不透明度と寸法のみを有効化した円形自動ブラシ`autobrush_300px.kpp`、座標`(200, 200)`から`(300, 300)`への2点入力、傾き・回転・接線筆圧・時刻・速度0、遠近1、ミラーなし、不透明度1、ワーカースレッド1本である。取り消しとUndoでは描画前のレイヤーおよび投影への完全一致を要求し、Redoでは同一実行内の完了結果との完全一致を要求する。ハッシュ不一致時は実画像をテスト出力先へ書き出して差分調査の起点とする。各テストケースの固定パラメーターと期待結果は次のとおりである。

| 契約ケース | 基準条件からの変更点 | 期待される描画領域 | 画素の一致基準 |
| --- | --- | --- | --- |
| 基準ストローク | 両端とも筆圧1.0、選択範囲なし | `QRect(50, 50, 385, 385)` | [autobrush-finished-projection.png](../../libs/ui/tests/data/freehand-contract/autobrush-finished-projection.png)に対しRGB完全一致、アルファ差8ビット値で±3以内とする |
| 一定の中間筆圧 | 両端の筆圧を0.5に変更 | `QRect(126, 126, 234, 234)` | レイヤーと投影が完全一致し、正規化RGBA8888全画素のSHA-256が`ffdae59742d86fcfcc3764eeb7d2e82c126cd9cb08fb7c7c97a94e8b46cd5bb9`と一致する |
| 筆圧の連続変化 | 開始筆圧0.25から終了筆圧1.0へ変化 | `QRect(154, 154, 229, 229)` | 正規化RGBA8888全画素のSHA-256が`e9740f2b00ef8670a37aade2c4f96cec8197dfc96eb3e18adcc20f938b5f87c0`と一致する |
| 乱数センサー経路 | 寸法センサーをFuzzy Dabにし、`KisStrokeRandomSource`へ種17を指定 | `QRect(142, 142, 271, 271)` | 正規化RGBA8888全画素のSHA-256が`34a090d8b904e9950f2bf7868b2c7b1f78c2d5bb3ddb8a531a90f203721c21d3`と一致し、種18では異なる画素結果になる |
| スタンプ間隔変更 | 自動ブラシの間隔を0.1から0.25へ変更 | `QRect(50, 50, 353, 353)` | 正規化RGBA8888全画素のSHA-256が`8bdf0e95ea7526b6289bf2393397c7bb005b69da6866891c2cb12bf991d7f210`と一致する |
| 速度センサー応答 | 寸法センサーをSpeedにし、2点の速度を0.5に固定 | `QRect(125, 125, 235, 235)` | 正規化RGBA8888全画素のSHA-256が`3c7c2e19b4b91a27b8d1ddb1068db753012e01f98244eb9e6f688026db4f551a`と一致する |
| 矩形選択によるクリップ | 画像座標`QRect(225, 225, 100, 100)`の選択範囲を追加 | `QRect(225, 225, 100, 100)` | 選択外の全画素が描画前と完全一致し、正規化RGBA8888全画素のSHA-256が`4f5b7f971268c853d893a2c6c25d805cb354eef8c1d6c26fffeaac5dafa4d219`と一致する |

### 公開APIの振る舞い契約

自動テストでは、呼び出し側から観測できる戻り値、状態遷移、シグナル通知の順序、副作用、エラー条件、ドメイン上の不変条件を検証する。リファクタリングを行う前に対象APIの呼び出し箇所と既存テストを確認し、維持すべき保証を観測するテストを実行する。テストコードと`CMakeLists.txt`を検証内容および実行方法の正本とする。

各テストは、失敗したときに利用者や呼び出し側から見てどの機能が壊れるかを説明できる粒度で保守する。ソース互換性やABI互換性の明示的な要件がある場合を除き、内部構造や実装手順だけを固定するテストやAPIごとの機械的な対応表は作成しない。実装の内部整理を不要に妨げるためである。

入力イベントの変換とブラシ画素の生成は別々の契約テストで検証する。[KisToolProxyContractTest.cpp](../../libs/input/ui/tests/KisToolProxyContractTest.cpp)ではマウス、タブレット、単点タッチの開始・継続・終了、文書座標への変換、筆圧・傾き・回転・時刻の受け渡し、ツールが開始を拒否した際の未受理応答を検証する。マウス入力の既定値は筆圧1、傾き0、回転0である。`run-test`では指定したテストターゲットと宣言済みの依存ターゲットだけを構築する。

### 投影更新と表示画素の比較規則

[KisCanvasUpdatesCompressorContractTest.cpp](../../libs/ui/tests/KisCanvasUpdatesCompressorContractTest.cpp)では、空の更新矩形の除外、キューが空から非空へ変わる際の起動通知、投入順の取り出しを検証する。既存の更新矩形を完全に包含する新しい同一詳細度の更新が届いた場合は古い圧縮可能な更新だけを除去して末尾へ追加し、部分重複、詳細度の異なる更新、全面更新マーカーはそのまま残す。

[kis_prescaled_projection_contract_test.cpp](../../libs/canvas/tests/kis_prescaled_projection_contract_test.cpp)では画像座標から表示用投影への拡大縮小と更新矩形を検証し、[KisQPainterCanvasDrawImageContractTest.cpp](../../libs/ui/tests/KisQPainterCanvasDrawImageContractTest.cpp)では表示用投影からウィジェット面への描画転送を検証する。製品コードとテストの双方で[kis_qpainter_canvas_draw_image.h](../../libs/ui/canvas/kis_qpainter_canvas_draw_image.h)を共有する。

| 固定条件 | 比較規則 |
| --- | --- |
| 8×8画像、恒等変換、更新矩形`(2, 3, 3, 2)` | 更新矩形内の画素が完全一致し、矩形外は元の背景色を保つ |
| 8×8画像、等倍の水平鏡像および90度回転 | 不透明度は完全一致とし、座標を符号化した赤・緑は各1、青は2以内の誤差を許容する。1画素内側の標本採取を既知の端数誤差として許容しつつ、理想値との完全一致も合格とする |
| 16×16描画先、中央8×8の不透明領域、17.3度回転 | 投影21×21、変換後の外接矩形11×11、非透明画素領域10×10の包含関係が成立する |
| 上記17.3度回転の境界画素 | 透明168〜184画素、半透明20〜36画素、不透明48〜64画素の範囲に入り、半透明アルファの最小値が1〜32、最大値が160〜254に入る |
| 上記17.3度回転の不透明内部 | 色値から逆算した元画像座標と逆変換座標のx・y誤差が各0.05以下、青成分の誤差が1.1以下になる |

補間方式と描画バックエンドが異なるため、等倍の鏡像・直交回転における許容誤差を任意角回転やGPU描画のテストへそのまま流用してはならない。QtやGPUドライバーの更新で画素比較値が変動した場合は、固定入力で差分を採取した上で幾何的な包含関係と画素値比較を切り分け、維持すべき契約、既知の誤差、未確定事項に分類する。許容基準を変更する際は対応Issueに根拠を記録し、対象テストの20回反復実行と隣接テストで安定性を確認する。表示経路の最適化は[Issue #62](https://github.com/serika12345/librepaint/issues/62)で扱い、観測契約の拡充は[Issue #61](https://github.com/serika12345/librepaint/issues/61)で扱う。

### ファイル入出力

文書の読み書きでは、`KisDocument`から`libs/impex/ui`の`KisImportExportManager`へ処理を委譲する。`libs/impex`の`KisImportExportFilterRegistry`でMIME型に対応する`Krita/FileFilter`プラグインを選択し、`KisImportExportFilter::convert()`を呼び出す。

- KRAやORAなどのコンテナー形式では、`libs/resources/storage`の`KoStore`を通じてZIPアーカイブとディレクトリー構造を同じインターフェースで読み書きする。
- XML名前空間と逐次書き出しは`libs/serialization/xml`で扱う。
- 各画像形式のコーデック呼び出し、形式別オプション画面、外部ライブラリー接続は`plugins/impex/<format>/`に置く。
- 形式探索、エラー分類、書き出し前検査は`libs/impex`に置き、非同期書き出し、警告表示、アトミック保存の制御は`libs/impex/ui`に置く。
- iOSやAndroidのファイルピッカーおよびコンテンツURIの差異は、Qtのファイル抽象とOS境界コードで吸収してから共通の`KisDocument`経路へ合流させる。

`KisImportExportFilter`の公開クラスとABIは`kritaimpex`に属し、内部実装は状態とタグを扱う`KisImportExportFilter.cpp`、進捗通知の`KisImportExportFilterProgress.cpp`、設定管理の`KisImportExportFilterConfiguration.cpp`および`KisImportExportFilterSavedConfiguration.cpp`、書き出し能力判定の`KisImportExportFilterCapabilities.cpp`および`KisImportExportFilterColorModels.cpp`、保存後検証の`KisImportExportFilterVerification.cpp`および`KisImportExportFilterZipVerification.cpp`に分かれている。同様に、読み込み時の利用者確認を扱う`kritaimpexuserfeedbackobjects`、アニメーション出力設定を扱う`KisAnimationRenderingOptions*.cpp`、データURLを含むリモートURL取得を扱う`kritaimpexremotefilefetcherobjects`も個別のCMakeオブジェクトターゲットとして最小依存でビルドでき、`kritaimpex`または`kritaimpexui`へ集約される。

## 変更内容から見る場所

| 変更したい内容 | 最初に見る場所 | 次に確認する境界 |
| --- | --- | --- |
| 起動順序、コマンドライン引数、多重起動防止 | `krita/main.cc`、`libs/application/ui/orchestration/KisApplication.*` | `KisPart`、`KisMainWindow`、`KisBuildChannel`、OS別分岐 |
| Windows実行ファイル固有の起動処理 | `krita/windows_stub_main.cpp`、`krita/CMakeLists.txt` | DLL側の`krita_main`、配布ディレクトリー構成 |
| iOSのライフサイクル、Apple Pencil、メモリー警告 | `krita/KisIOS*.mm`、`krita/main.cc` | `plugins/extensions/iostouchui`、開発マニュアルの実機検証手順 |
| メニュー項目、ショートカット、アクション | `krita/krita.action`、`krita/krita5.xmlgui`、該当する`KisViewManager`機能 | アクションID、各プラグインの`*.action` |
| Qtリソースの追加と変更 | `krita/krita.qrc`、`krita/CMakeLists.txt`の`krita_QRCS` | リソースURL、`Q_INIT_RESOURCE`、iOSの静的リソース監査 |
| ウィンドウ、ドッカー、キャンバス画面 | `libs/application/ui/workspace`、`libs/ui/canvas`、`plugins/dockers` | `KisMainWindow`、`KisViewManager`、`KisCanvas2` |
| 入力プロファイル、ショートカット、タッチジェスチャ | `libs/input`、`libs/input/ui` | 選択中ツール、Qtプラットフォームイベント、OS別の入力統合 |
| ツールの操作ロジック | `plugins/tools`、`libs/tools` | `libs/ui/tool`、`KoToolRegistry`、アクション定義 |
| ブラシエンジンとプリセット処理 | `plugins/paintops`、`libs/brush` | `libs/painting/strokes`、`libs/resources`、`libs/pigment` |
| レイヤー、マスク、画素タイル、投影合成 | `libs/image` | `KisNode`、`KisPaintDevice`、`KisUpdateScheduler` |
| Undo履歴と非同期ストローク実行 | `libs/painting/undo`、`libs/painting/strokes`、`libs/image/commands*`、`libs/image/kis_strokes_queue.*` | ストローク戦略の排他・順序属性 |
| 色空間、ICCプロファイル、混色合成 | `libs/pigment`、`libs/color`、`plugins/color` | LCMS2、OpenColorIO、キャンバスの表示色変換 |
| ベクター図形と図形選択 | `libs/flake`、`libs/basicflakes`、`plugins/flake` | `libs/ui/flake`、SVGの読み書き |
| ブラシやパレットなどのリソース管理 | `libs/resources`、`libs/resources/ui` | リソースDB、ローダーレジストリー、同梱バンドル、タグ画面 |
| 描画設定ウィジェット | `libs/tools/ui` | パレット、合成モード、プリセット選択画面 |
| KRA形式の内部構造とZIPコンテナー | `plugins/impex/libkra`、`plugins/impex/kra`、`libs/resources/storage` | `KisDocument`、メタデータ、XML直列化 |
| ファイル形式探索、MIME判定、書き出し前検査 | `libs/impex` | `KisImportExportFilterRegistry`、`KisImportExportFilter`、プラグインJSON |
| 文書入出力の進行、通知、クリップボード、動画書き出し | `libs/impex/ui`、`libs/impex/animation` | `KisDocument`、確認ダイアログ、各OSのメディア書き出し実装 |
| PNG、PSD、Procreate、CLIP、RAWなどの個別形式 | `plugins/impex/<format>` | `libs/impex`のフィルター契約、プラグインJSON、Nixの依存定義 |
| スクリプト用APIとPythonプラグイン | `libs/libkis`、`plugins/python` | API・ABI互換性、PythonおよびPyQt6の同梱構成 |
| Qt QuickのQML部品 | `qmlmodules` | Qt Quickのリンク条件、iOSの静的QML組み込み設定 |
| CMakeの共通ビルド設定 | ルート`CMakeLists.txt`、対象ディレクトリーの`CMakeLists.txt` | CMakeオプション、ターゲットの公開依存、`nix/build-configuration/` |
| OS別の依存ライブラリーとアプリ構築 | `flake.nix`、`nix/<platform>/` | 依存派生物、`nix/build-source.json`、ランタイム組み立て |
| パッケージング、署名、実機配備、OSサムネイル統合 | `packaging/<platform>/`、`krita/integration/`、`krita/thumbnailer/` | Nix出力との受け渡し、署名鍵を使う外部工程、MIME／UTI宣言 |
| ブランド資産、アイコン、アプリケーション識別子 | `packaging/ios/brand-assets`、`krita/pics/branding`、`KisBuildChannel` | 互換識別子、各OSのバンドル情報、ライセンス帰属表示 |

## ディレクトリーの責務一覧

| パス | 主な役割 |
| --- | --- |
| `krita/` | 実行ファイルの入口、アプリケーション資産、OS別のライフサイクル・サムネイル統合 |
| `libs/global`、`libs/widgetutils`、`libs/widgets` | 共通ユーティリティー、Qt補助部品、汎用ウィジェット |
| `libs/application`、`libs/application/ui` | 設定管理、スナップ方針、OSとのファイル交換、起動制御、メインウィンドウ、ワークスペース |
| `libs/ui` | 文書、キャンバス、リソース、図形、入力、ツールの画面表示と接続処理 |
| `libs/document` | 文書セッション状態、ファイルと自動保存・復旧の管理、文書関連ダイアログと履歴接続 |
| `libs/canvas` | 座標変換、投影キャッシュ表示、表示色変換、アニメーションフレームキャッシュ |
| `libs/input`、`libs/input/ui` | 入力イベントの照合、Qtイベント接続、ショートカット設定画面、OS別の入力統合 |
| `libs/tools`、`libs/tools/ui` | ツールの操作状態と描画入力計算、ツール設定画面 |
| `libs/image` | 画像、ノード階層、画素タイル、投影合成、ストロークキュー、更新スケジューラー |
| `libs/painting` | 描画ストローク戦略、画像・キャンバスのUndo処理、画像メタデータ、描画リソーススナップショット |
| `libs/brush`、`libs/pigment`、`libs/color` | ブラシ先端データ、色空間と混色演算、OS色管理連携 |
| `libs/flake`、`libs/basicflakes` | ベクター図形モデルと図形操作基盤 |
| `libs/resources`、`libs/resources/ui` | リソースDB、検索、タグ、バンドル読み込み、リソース管理画面 |
| `libs/resources/storage`、`libs/serialization/xml` | ZIP・ディレクトリーコンテナー入出力とXML直列化 |
| `libs/psd*` | PSD形式の共通データ構造と読み書き補助 |
| `libs/koplugin` | プラグインのメタデータ照会と動的・静的ローダー |
| `libs/impex`、`libs/impex/ui`、`libs/impex/animation` | ファイル形式フィルター基盤、入出力の進行・通知管理、アニメーション動画出力 |
| `libs/libkis` | スクリプトおよび外部制御向けの公開ラッパーライブラリー |
| `plugins/` | ブラシエンジン、ツール、フィルター、ドッカー、ファイル形式などのプラグイン実装 |
| `qmlmodules/` | テキストツールなどで使用するQt QuickのQMLコンポーネント |
| `nix/` | 各プラットフォームの外部依存、アプリケーションコンパイル、配布物組み立てのNix式 |
| `packaging/` | インストーラー、バンドル調整、署名、ライセンス目録、端末配備スクリプト |
| `cmake/` | パッケージ検出モジュール、ビルド補助マクロ、プラットフォーム検査 |

## ビルドと配布の構造

![Nixビルドと配布の構造](build-architecture.svg)

図の編集元は[build-architecture.d2](build-architecture.d2)である。

[flake.nix](../../flake.nix)で公開出力名とパッケージ群を束ね、OS別の具体的な構築定義を`nix/<platform>/`へ分けている。ビルドの派生物は次の3段階に分離している。

1. Qt、KDE Frameworks、各種コーデックなどの外部依存ライブラリーを構築する段階である。
2. 許可リストで絞り込んだLibrePaintのソースコードをコンパイルする段階である。
3. 実行時ライブラリーの束ね、アーカイブやインストーラーの作成、署名、端末配備を行う段階である。

依存構築、本体コンパイル、パッケージ化の3段階を別々のNix派生物に分け、文書やパッケージスクリプトだけを編集した際に1時間以上かかる本体コンパイルや外部依存の再構築が発生しない構造にしている。Apple証明書によるコード署名、GPG署名、端末への転送といった秘密鍵や外部機器を扱う工程はNixサンドボックスの外側である`packaging/`および`scripts/platform/`のスクリプトで実行する。

LinuxのAppImage構築では実行時ツリーを組み立て、基礎依存のビルド時に消去された不要パスをRPATHから取り除いた上で圧縮する。OpenColorIOの探索パスは依存定義側で設定し、完成後の監査スクリプトですべての共有ライブラリー参照、動的リンカー、必須プラグインの収録を検査する。またLinuxの`libs/color`ではQt DBusの有無に応じて`kritacolord`とダミー実装を切り替える。

macOSではPythonおよびPyQt6の実行時Frameworkを本体コンパイルから独立したNix派生物として構築する。`packaging/macos`のスクリプトでNix出力からライブラリー、プラグイン、データ資産を`.app`バンドル内へ収集して相対参照へ書き換え、署名前後およびDMG作成後の各段階でMach-Oの依存閉包と署名を監査する。

### iOSの依存構築とIPAパッケージ化

iOS向けビルドでは公開ソースアーカイブ、パッチ、ホスト側ビルドツールをNixで固定し、外部ライブラリーをパッケージ単位の派生物として個別に構築する。[nix/ios/default.nix](../../nix/ios/default.nix)と`nix/ios/mk-ios-*.nix`で共通のクロスビルド境界を定義し、`nix/ios/packages/`に個別ライブラリーのレシピを置く。Apple ClangとiPhoneOS SDKはホスト上のXcodeから供給し、`__impureHostDeps`を宣言した派生物だけにXcodeへの参照を許可する。XcodeとSDKのバージョンは`Info.plist`から読み取って固定値と照合する。

コンパイル済みの全依存ライブラリー間でXcode、SDK、Clangのバージョンとビルド番号、最小対応OS、arm64アーキテクチャを一致させる。ビルド中に走るコード生成ツールはNixのホストコンパイラーで構築し、対象ライブラリーはApple Clangで構築する。CMakeと`pkg-config`の探索対象は宣言済みのiOS向け依存だけに限定し、ヘッダーのみのパッケージは`iosTargetIndependent = true`としてXcodeへの依存を持たせない。

生成された静的アーカイブはタイムスタンプを正規化し、全オブジェクトのアーキテクチャ、プラットフォーム種別、最小OSバージョン、SDKバージョン、シンボル重複、およびXcodeや一時ディレクトリーの絶対パス混入を検査する。さらに各ライブラリーの公開CMakeターゲットから推移的リンクが通ることを単体検査し、`ios-dependencies`で採用依存一式を集約した後に`kf6-consumer-check`でQtとKDE Frameworksを含む最終リンクを検証する。

| 依存ライブラリー | 検証して維持するリンク契約 |
| --- | --- |
| libpng | `PNG::PNG`の指定でzlibを含むリンクが完結する |
| FreeType | `Freetype::Freetype`の指定だけでzlibとlibpngが推移的に解決される |
| HarfBuzz | FreeType連携と配置パスに依存しないCoreText参照を維持する |
| Fontconfig | ホスト用生成ツールはiPhoneOS SDKを外したNixコンパイラーで構築し、利用側はXML、FreeType、生成設定を含む5つのアーカイブをリンクする |
| Expat、LCMS2、Eigen、xsimd | インストール済みのCMakeターゲットをそのまま利用でき、xsimdではarm64 NEONコードをコンパイルできる |
| libunibreak | リポジトリ内の`Findlibunibreak.cmake`からUTF-8改行判定APIをリンクできる |
| libjpeg-turbo | JPEGとTurboJPEGの静的ターゲットを個別にリンクでき、arm64 NEONオブジェクトを含む |
| Exiv2 | 監査済みのメタデータ機能、JPEG／Exifおよび文字コード変換、zlib依存、SDKパスに依存しない`-liconv`指定を維持する |
| Boost | Xcodeに依存しないヘッダー派生物と、Appleツールチェーンによる利用側コンパイル検査を分離する |
| Immer、Zug | 再配置可能なCMake設定、同一メジャーバージョンの適合判定、C++14／C++17要件を公開する |
| Lager | `lager`ターゲットからBoostおよびZugヘッダーとC++17要件を伝播し、デバッガー用のImmer／Cereal参照は任意ヘッダーへ分離する |
| libintl | `gettext-runtime/intl`のヘッダーと静的アーカイブを対象出力とし、`Intl::Intl`からgettext関数群とiconvおよびCoreFoundationをリンクする |
| FriBidi | Mesonのホスト・ターゲット定義を分離して7個のテーブル生成器をmacOS上で実行し、`libfribidi.a`と`fribidi.pc`を公開する |

IPA作成派生物はビルド済みの`LibrePaint.app`だけを入力に取る。エントリ順序、タイムスタンプ、Unix権限を正規化し、シンボリックリンク、特殊ファイル、不正・重複パス、余分なZIP属性、DOS読み取り専用属性、ステージングツリーとの差分を検査する。Nix出力のIPAは未署名とし、開発端末への署名と転送は配備用コピーに対して実行する。詳細な手順は[開発マニュアル](DEVELOPMENT.md#iosipados)で定める。

### Windowsのクロスビルドと依存供給

Windows向けビルドではLinuxホスト上のMinGWクロスツールチェーンを用い、ホストで実行するコード生成ツールとWindows向けのヘッダー・ライブラリーを分離する。CMakeではホスト判定に`CMAKE_HOST_*`、ターゲット判定に`WIN32`とツールチェーン変数を使い、配布機能に必須の依存ライブラリーが欠けている場合は構成段階で失敗させる。

上流ライブラリー固有のパッチはNixのパッケージ定義側に置き、暫定的な回避策には対応Issueと除去条件を明記する。MinGW向け`libjxl`の定義は`flake.nix`で管理しており、本体コンパイルと配布パッケージへ同一のランタイムDLLを供給する。完成したパッケージに対しては必須プラグインの収録と`bin/`配下のDLLによるインポート解決を自動監査する。関連する改善課題は[Issue #68](https://github.com/serika12345/librepaint/issues/68)で管理する。
