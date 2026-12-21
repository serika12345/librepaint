# ストローク予測器の構成：OSへの委譲と内蔵モデル予測器

## 目的と対象範囲

この文書では、自由描画の予測線に用いる予測器を共通インターフェースとプラットフォーム別の実装へ分離する設計を定める。予測線はペンの移動履歴から少し先の座標を推定して表示層だけに描く仮の線であり、実際の入力が届くと確定した線へ置き換わる。予測点から画面上の画素を生成する描画経路は[`l2p-prediction-rendering.md`](l2p-prediction-rendering.md)で定める。

予測線はキャンバスの表示にのみ反映し、文書の画素データ、取り消し履歴、保存ファイルには影響を与えない。設定から有効・無効を切り替えられる。関係する指標はペン先と表示された線の端との距離および停止時のはみ出しを測る`l2p.residual_px`、`l2p.stop_overshoot_px`、`l2p.stop_retract_px`であり、要件は[`CHARTER.md`](CHARTER.md)の予測の線の条項に従う。

## プラットフォーム別の方針と根拠

iPadOSとAndroidではOSが提供する予測APIへ委譲し、Windows、macOS、LinuxではAOSPのモーション予測モデルを実行する内蔵予測器を使用する。アプリケーション内部では全プラットフォーム共通の`KisStrokePredictor`インターフェースを通じて予測点を扱う。

各プラットフォームの標準APIおよびQt 6.12.0のイベント配送経路における予測機能の有無は次のとおりである。

| プラットフォーム | OSまたは標準APIの予測機能 | Qt 6.12.0の入力経路 |
| --- | --- | --- |
| iPadOS | `UIEvent.predictedTouches(for:)`でシステムの予測タッチを取得できる。Appleの仕様ではイベントごとに破棄する一時データとして扱うことが求められている | `quiview.mm`でApple Pencilから読み取る対象は`coalescedTouchesForTouch:`の実測点のみである |
| Android | Android 14以降のAPI 34にスタイラス向けの`android.view.MotionPredictor`が用意されている | `QtInputDelegate.java`のタブレット経路では`MotionEvent`の最新座標と`getEventTime`のみが送られる |
| Windows | `IDCompositionDelegatedInkTrail`の`AddTrailPointsWithPrediction`はアプリが渡した予測点を描画するAPIであり、予測点の算出自体はアプリ側で行う | `qwindowspointerhandler.cpp`では`GetPointerPenInfoHistory`から実測点の履歴のみを読み取る |
| macOS | AppKitの`NSEvent`にはタッチやペン位置の予測APIが用意されていない | タブレット入力処理では実測点のみを扱う |
| Linux X11 | XInput2プロトコル仕様に予測点の規定はない | `qxcbconnection_xi2.cpp`では実測点のみを扱う |
| Linux Wayland | `tablet-v2`プロトコル仕様に予測点の規定はない | `qwaylandinputdevice.cpp`では実測点のみを扱う |

Qtの`qevent.h`と`qeventpoint.h`にも予測点を保持する構造はない。Qtの標準イベント経路から得られる情報はどのOSでも実測点とその履歴に限られるため、iPadOSとAndroidでOSの予測機能を利用するにはQtイベント処理の手前にプラットフォーム固有の取得コードを置く必要がある。

単一のインターフェースの背後にOSの予測APIへの委譲実装とアプリ内蔵の予測実装を並べる構造は、AndroidXの`MotionEventPredictor`でも採用されている。AndroidXはApache-2.0ライセンスであるためコードの流用は行わず、構造のみを参考に独自実装としている。GPL-2.0-or-laterのソースファイルと組み合わせた際のライセンス互換性の問題を避けるためである。

## 部品構成

| 部品 | 配置先 | 役割 |
| --- | --- | --- |
| `KisStrokePredictor` | `libs/tools` | 実測点の追加、予測時間幅を指定した予測計算、状態リセット、予測元の種別取得を定める共通インターフェースである |
| `KisStrokeSampleHistory` | `libs/tools` | 起点から最新の実測点までの標本履歴を管理する |
| `KisAospModelStrokePredictor` | `libs/tools` | Windows、macOS、Linuxで使用するAOSPモーション予測モデルベースの予測器である |
| `KisTfliteMiniModel` | `libs/tools` | `.tflite`形式のモーション予測モデルを外部ライブラリーなしで読み込み、モデルに含まれる3種類の演算を実行する推論器である |
| `KisPlatformStrokePredictor` | `libs/tools` | OSから受け取った予測点を環状バッファから取り出し、共通の予測結果形式へ変換する予測器である |
| `KisPlatformPredictionBuffer` | `libs/tools` | OSの予測点を実測点のイベント時刻をキーとして保持する排他制御付きの環状バッファである |
| `KisStrokePredictionCap` | `libs/tools` | すべての予測実装の出力に対して予測移動量の上限を同一規則で適用する後処理クラスである |
| iOSの予測供給元 | `krita/KisIOSPredictedTouches.mm` | UIKitのウィンドウに受動的なジェスチャ認識器を登録し、Apple Pencilの予測タッチを環状バッファへ格納する |
| Androidの予測供給元 | `packaging/android/apk/src/org/krita/android/MainActivity.java`および`libs/ui`のJNI橋渡し | スタイラス入力時に`android.view.MotionPredictor`を呼び出し、得られた予測点をJNI経由で環状バッファへ格納する |
| `KisStrokePredictorFactory` | `libs/ui/tool` | ストローク開始時に使用する予測器を1つ選択して生成し、ストローク終了まで固定する |
| 表示寿命の管理 | `libs/ui/tool/kis_tool_freehand.cc` | 確定線による置き換え、停止後の有効期限切れ消去、ペン離脱時の消去を全実装共通で担う |

`KisStrokePredictor`は本番の2系統の実装を切り替える境界であると同時に、記録済みストロークの再生テストで予測器を差し替えて比較するためのテスト境界としても機能する。

## インターフェース定義

```cpp
struct KisStrokePredictionSample {
    QPointF documentPos; // real point in document coordinates
    qreal timeMs = 0.0;  // Qt event time of the point, KoPointerEvent::time()
    qreal pressure = 0.0;
    bool tablet = false; // KoPointerEvent::isTabletEvent()
};

enum class KisStrokePredictionMiss { None = 0, MissingEntry = 1, IncompleteEvent = 2 };
enum class KisStrokePredictionSource { None = 0, IosSystem = 3, AndroidSystem = 4, AospModel = 6 };

class KisStrokePredictor
{
public:
    virtual ~KisStrokePredictor() = default;
    virtual void reset() = 0;
    virtual void addSample(const KisStrokePredictionSample &sample) = 0;
    /// horizonMs is how far past the latest real point the caller wants the
    /// prediction to reach, measured from that point's event time.
    virtual KisStrokePredictionResult predict(qreal horizonMs) const = 0;
    virtual KisStrokePredictionSource source() const = 0;
    virtual KisStrokePredictionMiss lastSampleMiss() const;
};
```

予測時間幅`horizonMs`には最新の実測点からの相対時間を渡す。`KoPointerEvent::time()`の時刻基準はプラットフォームごとに異なり、X11ではXサーバー時刻、Windowsでは32ビットで一巡するミリ秒値となるため、予測器の内部では表示時刻との絶対差を計算しない。呼び出し側では`KisPredictionHorizonEstimator`により入力から表示までの遅延の0.4分位点を8.0〜60.0msの範囲で推定して`horizonMs`を決める。推定値がまだ得られていない場合はモデルの出力長と4.1667msの積を用いる。

予測結果の`KisStrokePredictionResult`には予測元の`source`を含め、折れ線座標を起点、最新の実測点、予測点列の順に格納する。各フィールドの意味は次のとおり統一する。

| 項目 | AOSPモデル予測器 | OS委譲予測器 |
| --- | --- | --- |
| `velocity`、`speed` | 最新の実測点から末尾の予測点までの変位を予測時間で割った値である | AOSPモデル予測器と同じ定義である |
| `confidence` | 固定値1.0とする | 値が存在しないことを表す-1とする |
| `moveLength` | 最新の実測点から末尾の予測点までの折れ線の総長である | AOSPモデル予測器と同じ定義である |

## 標本履歴と移動量上限

`KisStrokeSampleHistory`では次の規則で入力標本を管理し、両方の予測器で起点の算出に共用する。

- 直前の標本と同一時刻の実測点が届いた場合は直前の標本を置き換える。
- 時刻が逆行した場合、または直前の実測点から`gapResetMs`以上の空白が生じた場合は履歴を破棄して新しい点から再開する。
- 最新の実測点から`anchorMs`、速度算出窓、`gapResetMs`、減速判定窓の最大値より古い標本を破棄する。ただし直前の1点は保持し、保持件数の上限は64点とする。
- 起点は最新の実測点から`anchorMs`以内で最も古い標本とし、該当範囲に最新の実測点しか存在しない場合は直前の標本を起点とする。

停止時の行き過ぎをOS委譲実装でも抑えるため、すべての予測結果に対して`KisStrokePredictionCap`で移動量の上限を適用する。最新の実測点から予測点列に沿った長さが上限を超えた場合は、長さが上限に一致する位置で折れ線を切り詰める。上限距離は設定値`strokePredictionMaxMoveDiameters`と現在のブラシ直径の積で算出する。

## 各予測実装の詳細

### AOSPモデル予測器

Windows、macOS、Linuxで用いる`KisAospModelStrokePredictor`では、AOSPの`frameworks/native`で公開されている`motion_predictor_model.tflite`を実行する。モデルの著作権はThe Android Open Source Projectにあり、Apache License 2.0の下で`krita/data/predictor/`に`AOSP-NOTICE.txt`とともに同梱している。モデルファイルのSHA-256は`66dd372bbbc7717cf64067c1257117d35d6a2c727506ea39cb1cb51b83d03bd7`であり、CMakeのインストール規則によって各OSの`share/krita/predictor`へ配置される。

推論器の`KisTfliteMiniModel`では`.tflite`ファイルを直接解析し、モデルに含まれる`CONCATENATION`、`FULLY_CONNECTED`、`GELU`の3演算を外部依存なしで実行する。読み込み時にはファイル識別子、演算種別、テンソル型、`GELU`の近似指定、`FULLY_CONNECTED`の活性化関数と重み形式、入出力シグネチャ名、バッファ境界を検査し、非対応のモデルは理由を記録して拒否する。作業メモリーは`load()`時に一括確保し、描画中の`run()`では確保済みの領域を再利用する。

`KisAospModelStrokePredictor`では直近5サンプルの極座標変位`r`・`phi`、筆圧、`tilt`、`orientation`から入力テンソルを組み立て、出力の`r`・`phi`列から予測点列を復元する。予測可能な最大時間幅はモデルの出力点数5と4.1667msの積である約20.8msとなり、呼び出し側から渡された`horizonMs`とこの上限のうち小さいほうまでを出力する。共通インターフェースの標本履歴は各点の傾きと方位角の実測値を保持しないため、入力の`tilt`は0とし、`orientation`にはAOSPの`pushSample`と同じ計算式で移動方向から算出した角度を渡す。

座標変換では、実測点の文書座標に`widgetToDocument`の逆変換を適用してウィジェット座標へ戻し、画面の`devicePixelRatio`に基づく画素比を掛けてモデル入力座標とする。出力された予測点は画素比で割ってから`widgetToDocument`の線形変換で文書座標へ写す。

既定値はアンカー24ms、移動量上限8直径、停止後の有効期限20ms、再サンプリング周波数240Hz、躍度による間引き有効である。240Hzの再サンプリングでは実測点間を補間した格子点をモデルへ入力する。減速時は距離の下限と躍度の間引きによって細かな振動や行き過ぎを切り落とす。調整用の環境変数には、モデルファイルパスを上書きする`LIBREPAINT_AOSP_MODEL_FILE`、再サンプリング周波数を変える`LIBREPAINT_AOSP_RESAMPLE_HZ`、躍度間引きを切り替える`LIBREPAINT_AOSP_JERK_PRUNING`、画素比を上書きする`LIBREPAINT_AOSP_PIXEL_SCALE`を用意している。`LIBREPAINT_AOSP_RESAMPLE_HZ=0`を指定すると再サンプリングを行わず実測点をそのまま入力する。設定キー`strokePredictionPredictor`は互換性維持のために残しており、未設定や別値を含めてすべて`aosp-model`として扱う。

モデルファイルが見つからない場合や検査で拒否された場合は予測を無効化し、ファクトリーから空ポインターを返してログに`Stroke prediction: model_unavailable`を出力する。モデルの読み込み結果はパスごとに1回`AOSP model: loaded ...`または`AOSP model: unavailable reason=<理由>`の形式で記録する。ストローク終了時の`reset()`では、受け取った実標本数、補間点数、時間間隔中央値、平均予測点数、間引き点数、推論時間の中央値・P95・最大値を`AOSP model stroke: ...`として1行出力する。

### OS委譲予測器と環状バッファ

- 各OSの供給元では、同一イベント内の最後の実測点からの座標差分と相対時刻`dtMs`の組をQtの論理画素単位へ変換して`KisPlatformPredictionBuffer`へ書き込む。
- バッファの各要素はイベント時刻のキー、合体された実測点数`coalescedCount`、予測点列を保持する。容量は250ms分とし、古い要素から順に上書きする。Androidでは`dispatchTouchEvent`がAndroid UIスレッド、描画ツールがQtスレッドで動くため、排他制御付きの環状バッファに値のコピーだけを格納してスレッド間の競合と読み取り前の消失を防ぐ。
- `KisPlatformStrokePredictor`では`addSample`に渡された実測点の時刻でバッファを検索し、同一時刻の実測点が`coalescedCount`個に達してそのイベントの末尾の実測点を受け取った時点で予測結果を生成する。途中の合体点を処理している間は直前の予測結果を維持する。
- 文書座標上の予測点は、`KisCoordinatesConverter`から取得したウィジェット座標から文書座標への線形変換行列で差分ベクトルを写像し、最新の実測点の`documentPos`へ加算して求める。回転、鏡像表示、ズームはこの線形変換に含まれる。整数座標に丸められる`KoPointerEvent::pos()`は差分計算に使わない。
- OSから返された予測点のうち`dtMs`が負の点だけを除外し、予測時間幅はOS側の出力に委ねる。
- 該当時刻の予測点がバッファに存在しない場合は直前の結果を保ったまま計測印`prediction_miss`を記録し、停止後の有効期限が切れた時点で予測線を消去する。ストローク途中で予測線の形状が急変するのを防ぐため、ストローク進行中に内蔵モデル予測器へ切り替える処理は行わない。

### iOSの予測供給元

- `krita/KisIOSPredictedTouches.mm`では、Apple Pencilのタッチだけを受け取る受動的な`UIGestureRecognizer`サブクラスをUIKitの`UIWindow`へ登録し、ウィンドウの可視化や前景復帰のたびに登録先を更新する。`cancelsTouchesInView`、`delaysTouchesBegan`、`delaysTouchesEnded`はすべて`NO`に設定し、既存のイベント配送を妨げない。UIKitではビューへの配送より先にジェスチャ認識器へタッチが渡るため、Qtが実測タッチを処理する前に予測点がバッファへ格納される。
- タッチ移動ごとに`predictedTouchesForTouch:`を読み取り、同一`UIEvent`の末尾の合体タッチからの差分座標と相対時刻を格納する。座標はQtと同じ対象ビュー上の`locationInView:`で取得する。
- 照合キーの時刻はQt 6.12.0の`quiview.mm`における`ulong(event.timestamp * 1000)`と同じ切り捨て式で算出する。Qt本体にはパッチを当てず、標準のQt 6.12.0をそのまま使用する。

### Androidの予測供給元

- `MainActivity.java`で`dispatchTouchEvent`をフックし、API 34以降の環境でスタイラス入力を受けた際にQtへイベントを渡す前で`android.view.MotionPredictor`を呼び出す。アプリケーションの`minSdkVersion`は28であるため、`MotionPredictor`を保持する内部クラスを`@RequiresApi(api = 34)`で分離し、API 34未満の端末でもクラス読み込みが失敗しない構造にしている。
- `ACTION_DOWN`の時点で`isPredictionAvailable`を評価して利用可否を記録し、`ACTION_MOVE`では`record`と`predict`を実行する。予測目標時刻はイベントのナノ秒時刻に16.7msを加えた値とし、`ACTION_UP`と`ACTION_CANCEL`ではジェスチャ終了の`record`のみを行って余分な予測点の送出を止める。
- 予測点の座標差分は物理画素からQtの論理画素へ変換し、`getEventTime`のミリ秒値をキーとしてJNI経由で環状バッファへ渡す。

### 予測器の選択順序

`KisStrokePredictorFactory::create`ではストローク開始時の押下イベントと設定を受け取り、次の優先順で予測器を決定する。

1. iOS環境で予測供給元が登録済みであり、押下イベントが`isTabletEvent()`を満たすApple Pencil入力である場合は`KisPlatformStrokePredictor`を選択する。指によるタッチ入力は対象から除く。
2. Android環境で`MotionPredictor.isPredictionAvailable`が真を返したスタイラス入力である場合は`KisPlatformStrokePredictor`を選択する。
3. 上記以外の環境および入力機器では`KisAospModelStrokePredictor`を選択する。モデルを読み込めない場合は空ポインターを返し、当該ストロークでは予測線を描画しない。

## 計測印と検証契約

描画遅延および予測精度の解析スクリプト`capture_analyze.py`と`analyze.py`では、次の計測印を用いて`prediction_source`別に指標を集計する。

| 計測印 | 記録時点 | 記録する値 |
| --- | --- | --- |
| `prediction_source` | ストローク開始時に予測器を選択した時点 | `extra`に`KisStrokePredictionSource`の整数値を記録する |
| `prediction_point` | 予測点を描画へ送出した時点 | 予測座標と、信頼度を1000倍した整数値またはOS委譲時の-1を`extra`に記録する |
| `prediction_miss` | 環状バッファに対応する予測点が見つからなかった時点 | 実測点の文書座標を記録する |

共通の契約テストでは擬似バッファを用い、時刻キーの照合、合体点数の待機、回転・鏡像・拡大・高DPIを含む差分ベクトルの座標変換、負の相対時刻の切り捨て、バッファ欠損時の保持動作、モデル不在時のフォールバック動作を検証する。

## 既知の制約

- iOSのQt実装では同一`UIEvent`内の合体タッチすべてに同じミリ秒時刻が付与される。仮にiOSで内蔵モデル予測器へフォールバックすると同一時刻の置き換え規則によって合体途中の点が履歴から落ちるため、将来iOSで内蔵モデル予測器を併用する場合は供給元から点ごとの高精度時刻を渡す拡張が要る。
- AndroidのQtタブレット入力経路では`MotionEvent`の最新座標のみが配送され、バッチ内の履歴標本は省略される。そのためAndroidでOS予測の対象外となる機器が内蔵モデル予測器へフォールバックした場合は入力標本がフレーム周期程度に粗くなる。
- 板タブレットやマウスでカーソルとしてブラシ輪郭を表示している場合、輪郭自体も表示経路の遅延を受けるため、遅延全体を予測線で補うと移動中に予測線の先端がブラシ輪郭より前へ出ることがある。

## 出典

- Apple, Minimizing latency with predicted touches: https://developer.apple.com/documentation/uikit/minimizing-latency-with-predicted-touches
- Apple, `UIEvent.predictedTouches(for:)`: https://developer.apple.com/documentation/uikit/uievent/predictedtouches(for:)
- AndroidX, `MotionEventPredictor.java`: https://android.googlesource.com/platform/frameworks/support/+/androidx-main/input/input-motionprediction/src/main/java/androidx/input/motionprediction/MotionEventPredictor.java
- AOSP, `MotionPredictor.cpp`: https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/libs/input/MotionPredictor.cpp
- AOSP, `motion_predictor_model.tflite`: https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/data/etc/input/motion_predictor_model.tflite
- Microsoft, `IDCompositionDelegatedInkTrail`: https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nn-dcomp-idcompositiondelegatedinktrail
- Wayland, `tablet-v2`: https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/stable/tablet/tablet-v2.xml
- X.Org, XInput2 Protocol: https://www.x.org/releases/current/doc/inputproto/XI2proto.txt
- Qt 6.12.0, `quiview.mm`: https://github.com/qt/qtbase/blob/v6.12.0/src/plugins/platforms/ios/quiview.mm
- Qt 6.12.0, `qwindowspointerhandler.cpp`: https://github.com/qt/qtbase/blob/v6.12.0/src/plugins/platforms/windows/qwindowspointerhandler.cpp
- Qt 6.12.0, `QtInputDelegate.java`: https://github.com/qt/qtbase/blob/v6.12.0/src/android/jar/src/org/qtproject/qt/android/QtInputDelegate.java
