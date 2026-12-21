# 文書パッケージの責務境界

## 目的と構成

この文書では、文書のセッション状態、ファイル操作、画面表示を個別のCMakeターゲットへ分離する設計境界を定める。変更と検証の影響範囲を責務単位に保ち、文書全体のライフサイクルならびに画像とアプリケーション本体の橋渡しは`KisDocument`で担う。

| ディレクトリー | CMakeターゲット | 担う範囲 |
| --- | --- | --- |
| `libs/document/session` | `kritadocument` | 文書の識別情報、変更状態、自動保存の状態、復旧状態を保持する |
| `libs/document/files` | `kritadocumentfiles` | 保存先の検査、バックアップ、自動保存ファイル名の決定、復旧候補の探索・読み込み・削除を担う |
| `libs/document/ui` | `kritadocumentui` | 履歴との接続と表示、文書情報の編集、読み込み・保存時の表示と通知、復旧候補の一覧表示を担う |
| `libs/impex/metadata` | `kritaimpex` | ファイル形式の読み書きと文書情報の表示で共有するメタデータの直列化を担う |

## 依存方向と境界

[libs/document/CMakeLists.txt](../../libs/document/CMakeLists.txt)では公開の依存先をQt Coreに限定している。[libs/document/files/CMakeLists.txt](../../libs/document/files/CMakeLists.txt)でも公開の依存先はQt Coreのみとし、`kritaglobal`と`kritaresourcestorage`は内部リンクにとどめている。そのため、セッション状態とファイル操作の2層は画面部品を持つ[libs/document/ui/CMakeLists.txt](../../libs/document/ui/CMakeLists.txt)から切り離して利用できる。画面表示側の各ソースファイルでは、入出力エラー、メタデータ、取り消し履歴、Qt Widgetsのうち実際に使う対象だけを直接参照する。

ファイル形式の選択と変換は`libs/impex`で扱う。文書情報の直列化処理は形式変換と共有し、自動保存中や変更済みといった状態は呼び出し側から値として渡す。復旧候補のプレビュー画像は文書管理側で生成し、画面表示側へは生成済みの`QIcon`を渡す。取り消し履歴との接続は`libs/document/ui/undo`に置き、既存の`KUndo2Stack`と`KUndo2Group`を利用する。

## 維持する振る舞いと保守手順

保存の成功、警告付きの成功、失敗、取り消し、バッチ処理時のダイアログ抑止、Qtシグナルの通知順序を契約として維持する。保存先パスとAndroidのコンテンツURI、バックアップの世代管理、自動保存ファイル名、復旧ファイルの削除は`libs/document/files`の契約テストで検証する。取り消しとやり直し、履歴の通知、操作名、アクションの有効・無効、復旧候補の選択と破棄は`libs/document/ui`のテストで検証する。

クラス間の依存は具象クラスへの直接参照を基本とする。抽象インターフェースを導入するのは、本番環境で切り替える複数の実装が存在する場合、値の受け渡しだけでは再現性のあるテストを組めない場合、外部入出力の差し替えが要件にある場合、またはクラスの移動では循環依存を解消できない場合に限る。抽象を導入する際は、呼び出し側、実装、契約テスト、オブジェクトの生存期間を同じ変更内で定義する。

責務境界を変更するときはこの文書、CMake定義、`package-boundaries.json`を合わせて更新し、対象のCTest、影響範囲のCTest、`verify-quick`、該当プラットフォームの境界検査を実行する。外部入出力のさらなる分離は[Issue #48](https://github.com/serika12345/librepaint/issues/48)で扱い、決定的な計算処理のテスト整備は[Issue #49](https://github.com/serika12345/librepaint/issues/49)で管理する。
