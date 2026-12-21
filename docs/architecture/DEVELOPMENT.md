# LibrePaint開発マニュアル

環境構築、日常の編集と試験、各OSの成果物作成、実機配備、保守の手順を本書にまとめる。
コマンドはリポジトリルートで実行する。`<...>`と`[...]`は置き換える値と任意引数を表す。

| やりたいこと | 本書の参照先 |
| --- | --- |
| 最初の準備、普段のビルドと試験 | [開発環境](#開発環境)、[編集と検証](#編集と検証) |
| macOS／Linux／Windowsのアプリを作る | [デスクトップ](#デスクトップ) |
| AndroidのAPK／AABを作る、端末で試験する | [Android](#android) |
| iPhone／iPadのIPAを作る、実機へ配備する | [iOS／iPadOS](#iosipados) |
| 依存物、キャッシュ、文書を更新する | [保守](#保守) |
| 作業を再開する、Issueへ結果を残す | [Issueによる作業管理](#issueによる作業管理) |
| 複数担当で実装する | [責務単位の並列実装](#責務単位の並列実装) |

## 開発環境

Nix（Flakes有効）とdirenvを用意し、シェルのdirenv連携を有効にする。
コンパイラー、CMake、Ninja、CTest、検査ツールはNixから供給する。

| 対象 | 構築ホスト | 増分構築の指定 |
| --- | --- | --- |
| macOS | macOS | `native` |
| Linux | Linux | `native` |
| Windows | x86_64 Linux | `windows` |
| Android ARM64／x86_64 | x86_64 Linux | `android`／`android-x86_64` |
| iOS／iPadOS arm64 | Apple Silicon Macと固定Xcode | `ios` |

初回に次を実行する。

```sh
direnv allow
```

以後は`.envrc`が`test`シェルを読み込み、`scripts/`を`PATH`へ追加する。
日常の作業は同じ環境と永続Ninja木を再利用する。

```sh
build-incremental native build krita
run-test kis_strokes_queue_test
verify-quick
```

自動処理など、direnvの環境を継承しないプロセスでは次の入口を使う。
主作業ツリーの評価済み`.direnv/flake-profile`を`nix print-dev-env`で読み込む。

```sh
./scripts/run-shared-test-env ./scripts/build-incremental native build krita
./scripts/run-shared-test-env ./scripts/run-test kis_strokes_queue_test
./scripts/run-shared-test-env ./scripts/verify-quick
```

初回プロファイル作成と、開発シェル・Flake入力・`flake.lock`・ソース絞り込みの変更後は、
`nix develop .#test`で環境を評価する。文書と図だけの場合は`nix develop .#docs`を使える。
ローカルFlakeの評価は作業ツリーをNix storeへコピーするため、通常の編集・試験には
評価済み環境を使う。追加ツールは必要な最小のNixシェルへ定義し、一時利用は`nix shell`で用意する。

## Nix ストアの肥大化の防止

`path:`形式のFlake評価は`.gitignore`を無視し、リポジトリー全体をNix storeへ複製する。
この複製は`build/`、`.cache/`、`.git/`を含み、1件で数十GiBになる。`nix eval --impure --expr`
の中の`builtins.getFlake`も同じ複製を作る。追跡されない150MBのファイルを持つ一時の
小さなGitリポジトリーでの実測は次のとおり。

- `builtins.getFlake (toString ./.)`は143MBを複製し、`build/`と`.git/`を含む。
- `builtins.getFlake "path:<パス>"`も同じ複製を作る。
- `builtins.getFlake "git+file://<パス>"`の複製は0MBで、追跡されたファイルだけを読む。
- `nix flake metadata .`などのCLIも、追跡されたファイルだけを読む。

LibrePaintは次の4つで発生を防ぎ、起きた複製を記録して片付ける。

1. `build/`、`.cache/`、`logs/`、`build-ios/`はリポジトリーの外の状態ディレクトリーへの
   シンボリックリンクにする。`.envrc`が`scripts/ensure-state-links.py`を呼び、
   置き場は環境変数`LIBREPAINT_STATE_ROOT`（既定`~/.local/state/librepaint`）の下の
   `<作業ツリー名>-<realpathのハッシュ>/`になる。
2. `scripts/nix-guard/nix`が`PATH`の先頭で`nix`の呼び出しを記録し、このリポジトリーを
   指す`path:`参照と、Gitが作業ツリーを認識できない場所でのFlake参照を終了コード2で
   拒否する。direnvのシェル、`scripts/run-shared-test-env`、`scripts/build-incremental`、
   `scripts/platform/enter-incremental-environment`がこのディレクトリーを`PATH`へ足す。
3. `scripts/check-store-hygiene.py`が、実体の状態ディレクトリー、8GiBを超える
   リポジトリーの見かけの大きさ、`/nix`の空きがボリュームの大きさに応じた下限
   （全体の15%を30〜100GiBに収めた値。1.3TiBで100GiB、228GiBで34GiB）未満を
   検査する。`--min-free-gib`で下限を指定できる。`verify`、
   `verify-quick`、`scripts/build-incremental`、`scripts/run-shared-test-env`が
   `nix`を呼ぶ前に実行する。
4. `scripts/store-guard.py`が`/nix/store`の`-source`を調べ、初めて見た1GiB超の複製を
   ログへ記録し、リポジトリーの複製と確認できたものを削除する。

### store-guardの有効化

```sh
mkdir -p ~/.config/systemd/user
cp scripts/systemd/* ~/.config/systemd/user/
systemctl --user daemon-reload
systemctl --user enable --now librepaint-store-guard.timer
loginctl enable-linger $USER
```

ログは`$LIBREPAINT_STATE_ROOT/nix-calls.log`（`nix`の呼び出し）と
`$LIBREPAINT_STATE_ROOT/store-guard.log`（初めて見た複製、削除、空きの警告）に置く。
`.envrc`も、`direnv`の読み込みから1時間ごとに`scripts/store-guard.py --if-due 3600`を
バックグラウンドで実行する。

### macOSでの有効化

macOSは、バックグラウンドのジョブが`~/Documents`を読めない（TCC）。導入するには、
`python3`にフルディスクアクセスを許可する必要がある（利用者が行うシステムの設定）。
許可しない場合は、direnvの読み込みから1時間ごとに動く。

macOSにはsystemdがないため、`scripts/launchd/dev.librepaint.store-guard.plist`を
`sed`で書き換えて`~/Library/LaunchAgents/`へ置き、`launchctl`で登録する。
plistの`@REPO@`はリポジトリーの絶対パス、`@HOME@`はホームディレクトリーに置き換える。

```sh
mkdir -p ~/Library/LaunchAgents "$HOME/.local/state/librepaint"
sed -e "s|@REPO@|$PWD|g" -e "s|@HOME@|$HOME|g" \
  scripts/launchd/dev.librepaint.store-guard.plist \
  > "$HOME/Library/LaunchAgents/dev.librepaint.store-guard.plist"
launchctl bootstrap gui/$(id -u) "$HOME/Library/LaunchAgents/dev.librepaint.store-guard.plist"
```

`StartInterval`は600秒なので、10分ごとに`scripts/store-guard.py`を実行する。
標準出力と標準エラーは`$LIBREPAINT_STATE_ROOT/store-guard.out`へ書く。
解除するときは次のとおり。

```sh
launchctl bootout gui/$(id -u)/dev.librepaint.store-guard
```

### 安全な書き方

`builtins.getFlake`へはリモートの参照だけを渡す。作業ツリーの評価には
`builtins.getFlake "git+file://$PWD"`を使う。属性だけを読むときは`nix eval .#<属性>`を使う。

### 違反したときの直し方

- 実体の状態ディレクトリーがある: 構築が動いていないときに
  `scripts/ensure-state-links.py --migrate`を実行する。
- `path:`参照を拒否された: 作業ツリーで`.#<output>`を使う。Gitの所有者や
  `safe.directory`の設定を直し、`git rev-parse --show-toplevel`が通るようにする。
- `/nix`の空きが少ない: `store-guard.log`で漏れた複製を確認し、不要な世代を削除する。

### NixOSの設定

管理者権限で、ストアの自動削除を有効にする。

```nix
nix.settings.min-free = "100GiB";
nix.settings.max-free = "300GiB";
```

### 既存の作業ツリーへの適用

既存の作業ツリーでは、構築が動いていないときに一度だけ次を実行する。

```sh
scripts/ensure-state-links.py --migrate
```

## 外部のバイナリキャッシュに載せる前の確認

`flake.nix`と`nix/`は、実験用の構築オプション、一時的な緩和、実験用の切り替えを残さない。
診断は評価時の上書き（`nix build --impure --expr`の`overrideAttrs`）と`--keep-failed`で行い、
リポジトリーには入れない。移行のための一時的な処理は、削除条件をコメントに書く。
外部のバイナリキャッシュには、次の確認を終えたFlakeで構築し直した派生物だけを載せる。

- `python3 scripts/check-flake-hygiene.py`が通る。この検査は、診断用の構築オプション
  （`ninjaFlags`、`makeFlags`と`buildFlags`の`-k`、`NIX_DEBUG`、`enableDebugging`、
  `separateDebugInfo`）と、目印のコメント（`EXPERIMENT`、`XXX`、`TEMP`、`DEBUG ONLY`）を
  `flake.nix`と`nix/**/*.nix`から列挙する。理由のコメント（`nixpkgs`、`Issue #`、
  `remove when`、`drop when`、`removal`）が同じ行か直前の行にある既存の行は対象にしない。
- `nix/dependency-policy.json`に、理由を調べていない`provisional`の項目がない。
  Androidは、キャッシュにある標準の`gradle_8`（8.14.6）を使い、JDK 17は各構築段階が`JAVA_HOME`で選ぶ。
- `nix/pyqt6-overrides.nix`と、darwinのPyQt6の修正を、nixpkgsがPyQt6 6.12.0と
  その修正を取り込んだ後に除く。
- 載せる派生物は、上の確認の後のFlakeで構築し直したものだけにする。

## 作業ツリーの作成と片付け

作業ツリーごとに`.direnv`と`build/nix-profiles`がNixのGCルートを作り、閉包を固定する。
作成だけして片付けないと、状態ディレクトリーと閉包が残り、ストアが肥大化する。
リポジトリーの中に作った作業ツリーは、`path:`の複製にも巻き込まれる。

作成には`scripts/new-worktree.py`を使う。置き場は`LIBREPAINT_WORKTREE_ROOT`
（既定`~/Documents/librepaint-wt`）の下で、リポジトリーの外になる。

```sh
scripts/new-worktree.py NAME --purpose "作業の目的" --new-branch NAME
scripts/new-worktree.py NAME --purpose "作業の目的" --branch BRANCH
scripts/new-worktree.py NAME --purpose "作業の目的" --detach REF
```

`--owner claude|opencode|user`で作成者を記録する。作成した作業ツリーでは
`build`、`.cache`、`logs`、`build-ios`が状態ディレクトリーへのシンボリックリンクになり、
台帳`$LIBREPAINT_STATE_ROOT/worktrees.json`
（既定`~/.local/state/librepaint/worktrees.json`）に名前、目的、作成者、
枝または参照、作成時刻が入る。

すでにある作業ツリーは移動せずに登録する。

```sh
scripts/new-worktree.py --adopt PATH --purpose "作業の目的"
```

片付けの一覧は`scripts/worktree-gc.py`で出す。既定は一覧だけで、最後の使用から
3日以内の作業ツリーと、`git worktree lock`をかけた作業ツリーは対象にしない。
最後の使用は、最終コミットの時刻と、状態の置き場の上から3階層の更新時刻のうち
新しいほうである。nixosでは毎日04:30に`--apply`が動く。Macではlaunchdが`~/Documents`を
読めないため、その日の最初の作業者の起動の前に`--apply`が動く。

```sh
scripts/worktree-gc.py
scripts/worktree-gc.py --days 14
scripts/worktree-gc.py --apply
```

一覧は`prunable`（ディレクトリーがない）、`unregistered`（台帳にない）、
`inside-repo`（リポジトリーの中）、`eligible`（片付けてよい）、
`needs-review`（変更、未push、最近の使用、ロック、利用中のプロセスなどがある）に分かれる。
`--apply`は`prunable`と`eligible`だけを処理し、作業ツリー、台帳の項目、
状態ディレクトリーを削除する。`unregistered`と`inside-repo`は削除しない。

`scripts/check-store-hygiene.py`は`prunable`、`inside-repo`、`unregistered`を違反にし、
`eligible`と台帳の4件超を警告にする。`scripts/store-guard.py`は1日1回一覧を取り、
片付けられる作業ツリーがあれば`oc.sh event`で知らせる。自動では削除しない。

## 編集と検証

### 増分構築

```sh
build-incremental <platform> <operation> [target]
```

| 操作 | 用途 |
| --- | --- |
| `path` | 選択中のNinja木を表示 |
| `configure` | CMake構成を同期し、依存方向と製品ターゲットの循環を検査 |
| `plan [target]` | 同期済みの構築計画をコンパイル・リンクせず表示 |
| `build [target]` | 対象と必要な依存物の変更分を構築 |
| `bootstrap [target]` | 初回または大きい構成変更後の構築基準を作成 |
| `cache-stats` | ネイティブ・Android・Windowsのコンパイラーキャッシュ統計を表示 |

プラットフォーム固有の追加操作は各OSの節と`build-incremental`の使用方法に従う。
ネイティブの`configure`、`plan`、`build`、`bootstrap`は、ルートの
`compile_commands.json`を選択中の構築木へ接続する。clangdはこの実際の構築条件を読む。

| 対象 | 永続構築木 | コンパイラーキャッシュ |
| --- | --- | --- |
| macOS／Linux | `build/tdd-macos`／`build/tdd-linux` | `.cache/librepaint/ccache/native` |
| iOS | `build-ios/krita/device-incremental/<構成指紋>` | `.cache/librepaint/ccache/ios` |
| Android ARM64／x86_64 | `build/android/<ABI>/<構成指紋>` | `.cache/librepaint/ccache/android`／`android-x86_64` |
| Windows | `build/windows/x86_64/<構成指紋>/ninja` | `.cache/librepaint/ccache/windows` |

iOS、Android、Windowsは依存定義ごとの環境を`build-ios/nix-profiles/`または
`build/nix-profiles/`へ固定する。製品ソースの編集では同じ環境・Ninja木・キャッシュを再利用し、
依存定義の変更では新しい構成指紋の木を使う。

#### 増分構築の木の起動

`build/tdd-linux/bin/krita`は、構築場所からの起動を拒否する（`krita/main.cc`が、実行ファイルの場所に`KRITA_BUILD_DIR`を含むときに`qFatal`を出す）。増分構築の後に木をインストール先へ展開し、そこから起動する。展開は数秒で終わる。

```sh
direnv exec . cmake --install build/tdd-linux --prefix <展開先>
direnv exec . env LD_LIBRARY_PATH=<展開先>/lib <展開先>/bin/krita
```

展開した実行ファイルはRPATHを持たないため、`LD_LIBRARY_PATH`で展開先の`lib`を指す。Qtなどの依存は開発シェルの環境から得る。性能計測（`scripts/perf/run.py`）の対象にするときは、開発シェルの環境変数を読み込み、`HOME`、`XDG_*`、`DISPLAY`を計測の値へ戻してから起動する小さな起動スクリプトを、対象の起動コマンドにする。製品のnix構築（`packages.<system>.librepaint-linux`）はKrita本体を全部コンパイルし直す（約1.5時間）ため、依存や配布物を変えるときだけ使う。

macOSでは、`scripts/platform/install-macos-incremental`で増分構築の木から起動できる`LibrePaint.app`を組み立てる。
G'MIC、Python、MLT、FFmpeg、Qtのプラグインの場所を示す起動用のプログラムは、`nix/macos/bundle-tools.nix`の2つのプログラムが加える。
配布用の`nix build .#librepaint-macos`も同じプログラムで組み立てるため、実行時の部品や起動時の環境変数を加えるときは、このファイルだけを変更する。
開発シェルの環境変数`LIBREPAINT_MACOS_BUNDLE_TOOLS`がプログラムの場所を示す。

```sh
build-incremental native build
scripts/platform/install-macos-incremental
open build/macos-app/LibrePaint/bin/LibrePaint.app
```

G'MICは初回に約2分で構築され、2回目以降の組み立ては約10秒で終わる。出力先は実行のたびに作り直される。
別の出力先は`--prefix`で指定する。アドホック署名は開発機での起動に使い、配布用の署名は`macos-deploy.py`が行う。

`krita`ターゲットはQMLのコンポーネント`kritaqmlcomponents`を依存に含むため、
`build-incremental native build krita`で構築した木を展開するとそのQMLモジュールも入る。

### 開発版とリリース版の同居

構築時の設定`LIBREPAINT_CHANNEL`で開発版とリリース版を分ける。値は`dev`と`release`で、
既定は`dev`である。増分構築とCMakeのプリセットでは開発版が作られ、Nixの配布物の出力では
`-DLIBREPAINT_CHANNEL:STRING=release`を指定してリリース版が作られる。
開発版とリリース版は同じ端末に導入でき、設定とリソースを分けて同時に起動できる。

| OS | リリース版 | 開発版 |
| --- | --- | --- |
| Linux | 設定は`~/.config/librepaintrc`、リソースは`~/.local/share/librepaint`、デスクトップファイル名は`io.github.serika12345.librepaint` | 設定は`~/.config/librepaint-dev`、リソースとログは`~/.local/share/librepaint-dev`、デスクトップファイル名は`io.github.serika12345.librepaint.dev` |
| macOS | 識別子は`local.librepaint.macos`、表示名は`LibrePaint` | 識別子は`local.librepaint.macos.dev`、表示名は`LibrePaint Dev`、設定とリソースの置き場にはLinuxと同じ接尾辞が付く |
| Windows | 設定は`%LOCALAPPDATA%\librepaintrc`、リソースは`%APPDATA%\librepaint` | 設定は`%LOCALAPPDATA%\librepaint-dev`、リソースは`%APPDATA%\librepaint-dev` |
| Android | アプリ識別子は`io.github.serika12345.librepaint`、表示名は`LibrePaint` | アプリ識別子は`io.github.serika12345.librepaint.dev`、表示名は`LibrePaint Dev` |
| iPadOS | 識別子は`local.librepaint.ipad`、表示名は`LibrePaint` | 識別子は`local.librepaint.ipad.dev`、表示名は`LibrePaint Dev` |

利用者ごとのファイルの置き場は`KisBuildChannel`で求める。書き込みには`appDataLocation()`などを、
読み込みの検索には`locate()`と`locateAll()`を使う。`QStandardPaths`で直接検索すると、開発版でリリース版のファイルが読み込まれる。

デスクトップでは、多重起動の判定の鍵にも開発版の接尾辞が付く。AndroidとiPadOSでは、
OSがアプリ識別子ごとに設定とリソースの置き場を分ける。

Androidの開発版のAPKは、`scripts/platform/android-dev-keystore`が返す開発用の鍵で署名する。
この鍵は初回の実行で状態ディレクトリーに作られ、以後の構築で使い回されるので、
開発版は端末のデータを保ったまま上書きで導入できる。
`scripts/perf/android-predict/check.sh`と`latency.sh`は開発版のアプリ識別子を対象にし、
リリース版のパッケージを端末に残す。

iPadOSの開発版を`scripts/perf/ipad-pen/install-dev.sh`で導入すると、識別子は
開発用のプロビジョニングプロファイルの識別子に置き換わる。

設定ファイルとリソースの置き場の名前は、LibrePaint 1.0.3の`kritarc`、`kritadisplayrc`、`kritashortcutsrc`、
`kritapykritarc`と`krita`から、`librepaintrc`、`librepaintdisplayrc`、`librepaintshortcutsrc`、
`librepaintpykritarc`と`librepaint`に変わった。起動の最初に`KisBuildChannel::migrateLegacyLocations()`が
呼ばれ、新しい名前のファイルやディレクトリーがない場合に1.0.3の名前のものが引き継がれる。
デスクトップでは、1.0.3がKritaと同じ置き場を使っていたため、元のファイルを残して複写する。
AndroidとiPadOSでは、アプリの中の置き場なので移動する。設定でリソースの置き場に1.0.3の既定の
ディレクトリーを指定していた場合は、その指定も複写先に書き換わる。自動保存の控えは、1.0.3の
`krita-`で始まる名前と現在の`librepaint-`で始まる名前の両方が復元の対象になる。

リリース版の設定を開発版へ引き継ぐ場合は、開発版を起動する前に設定ファイルを複写する。
Linuxでは次のコマンドを使う。

```sh
mkdir -p ~/.config/librepaint-dev
cp ~/.config/librepaintrc ~/.config/librepaintdisplayrc ~/.config/librepaintshortcutsrc ~/.config/librepaint-dev/
cp -a ~/.local/share/librepaint ~/.local/share/librepaint-dev
```

### 実装前の構築範囲監査

対象の実装、利用側、試験、CMake定義、対応Issueを読み、変更で守る結果を決める。
コードと試験を編集する前に、変更のない状態の増分計画と直接依存を確認する。
新設・拡張対象は、空の構築木で必要になるコマンド数を最も近い既存契約と比較する。

```sh
build-incremental native plan <target>
ninja -C "$(build-incremental native path)" -t commands <target> | wc -l
```

CMake定義とFile API応答で、試験が利用する具体的な所有者へ依存していることを確認する。
アプリ全体、全プラグイン集合、`all`、無関係なUIへの依存は、挙動変更の前に責務を分けて縮小する。
大きい構築範囲が必要な場合は、直接依存、工程数、縮小に必要な製品分割を会話で報告する。
Issueへの反映には、後述の「Issueによる作業管理」の依頼・文面承認手順を適用する。

公開ヘッダーの変更波及は、同期済みの構築木で変更前後を測定する。

```sh
./scripts/architecture/measure_change_impact.py \
  "$(build-incremental native path)" libs/global/KoID.h \
  --platform macos --owner-target kritaglobal --contract-target KoIDContractTest
```

直接取込み、推移的なコンパイル工程、翻訳単位、直接リンク、再リンク、空構築の工程数を
同じ条件で比較する。機械可読出力は`--json`、時間とキャッシュは`time`と`cache-stats`を使う。

### テスト駆動開発と既存試験

1. 利用者、操作、観測結果、失敗時の具体的な不具合を定める。
2. 最小の振る舞い試験を追加し、期待する最初の診断を確認する。
3. 契約を満たす製品変更を実装する。
4. 試験が成功したまま責務、依存方向、所有寿命、公開APIを整理する。
5. 影響範囲のCTestと必要なプラットフォーム検査を実行する。

既存試験は呼出元の必要な保証を維持する。宣言形状だけを固定する検査は、その互換性要件を
確認して保守する。互換性検査には利用者と維持対象を記載する。
振る舞いの試験は公開操作の結果を検証し、呼出元の必要な保証と合わせてレビューする。

画像試験はキャンバス、色空間、ブラシ、入力列、乱数種、並列実行条件、比較方法と出典を固定する。
基準画像は維持する契約、既知不具合、未確定事項へ分類して受け入れる。

### `.procreate`の読み込みの確認

`KisProcreateImportContractTest`では、テスト内で組み立てた`.procreate`の読み込みを検査している。
実物のファイルで確認するときは、環境変数`LIBREPAINT_PROCREATE_SAMPLE`にファイルのパスを渡して
`testImportSampleFile`を実行する。レイヤーの木が出力され、統合した画像が`<ファイル>.png`に書き出される。
書き出された画像を、同じファイルの`QuickLook/Thumbnail.png`と比べる。
色プロファイルの適用を確認するため、先に`kritalcmsengine`を構築する。

```sh
build-incremental native build kritalcmsengine
build-incremental native build KisProcreateImportContractTest
LIBREPAINT_PROCREATE_SAMPLE=<ファイル> QT_QPA_PLATFORM=offscreen \
  "$(build-incremental native path)/bin/KisProcreateImportContractTest" testImportSampleFile
```

### `.clip`の読み込みの確認

`KisClipImportContractTest`では、CLIP STUDIO PAINTの`.clip`の読み込みを検査している。
検査に使うファイルは、`plugins/impex/clip/tests/data/emptyimage.clip`に画素とレイヤーを加えて
テスト内で作る。実物のファイルで確認するときは、環境変数`LIBREPAINT_CLIP_SAMPLE`にファイルのパスを
渡して`testImportSampleFile`を実行する。キャンバスの大きさ、種類ごとのレイヤーの数、統合した画像と
ファイルに保存済みのプレビューとの画素の差が出力される。レイヤー名の出力と画像の書き出しは行わない。
構築にはSQLiteが要る。Linux、macOS、Windowsではnixpkgsの`sqlite`を、Androidでは
`nix/sqlite-amalgamation.nix`のソースから作る静的ライブラリーを、iPadOSではシステムの
`libsqlite3`を使う。配布用の構築では、SQLiteが見つからない場合に構成の段階で失敗する。
それ以外の構築では、プラグインが対象から外れて警告が出る。

```sh
build-incremental native build KisClipImportContractTest
LIBREPAINT_CLIP_SAMPLE=<ファイル> QT_QPA_PLATFORM=offscreen \
  "$(build-incremental native path)/bin/KisClipImportContractTest" testImportSampleFile
```

### 検証階層

| 変更範囲 | 実行する検証 |
| --- | --- |
| 文書 | 参照先と設計の整合をレビュー。図の変更はSVGを再生成 |
| 設計境界の方針・検査スクリプト | `verify-quick` |
| 構築・配布スクリプト | 変更した操作と成果物の境界検査 |
| 一つの振る舞いの変更 | `run-test <target> [ctest-regex]`、影響範囲CTest、`verify-quick` |
| 広い共有境界・統合 | `verify` |
| CMake構成 | 対応する`build-incremental <platform> configure`と対象構築・試験 |
| Nix出力・環境・依存・ソース絞り込み | `nix flake check --no-build --all-systems`、`scripts/check-rebuild-scope.py`、変更出力の構築 |
| 入力・描画・OS境界 | 対象機器の入力、保存、復帰、必要な画像・性能・同期検査 |
| 配布定義 | 名前付き`nix build`出力、成果物検査、対象OSでの起動と主要操作 |

`verify-quick`はパッケージ依存方針、公開ヘッダー、プラグイン登録と、設計境界を扱う
検査器・依存解析の試験を実行する。各OSの構成時に実CMakeグラフを検査し、
配布物の生成・導入時にバイナリーと実行時データの構成境界を確認する。

`run-test`の第1引数はCMakeターゲット、第2引数はCTest名の正規表現。
宣言済み依存だけを構築し、同じ構築木の`bin`から必要な製品プラグインを読み込む。
動的探索するプラグインは、その具体的なモジュールを試験のCMake依存へ追加する。

```sh
run-test kis_strokes_queue_test '^libs-image-kis_strokes_queue_test$'
ctest --test-dir "$(build-incremental native path)" \
  --output-on-failure -R '<影響範囲の正規表現>'
```

`verify`は高速検査、ネイティブ全ターゲットの構築、通常CTestを実行する。
macOSは`tdd-macos`、Linuxは`tdd-linux`のCMakeプリセットを使う。
両方とも`BUILD_TESTING=ON`、`KRITA_ENABLE_BROKEN_TESTS=OFF`、
`LIMIT_LONG_TESTS=ON`、`CRASH_ON_SAFE_ASSERTS=ON`。隔離した試験は原因・決定性・比較規則を
確認し、一件ずつ通常検査へ戻す。

構築とテストの並列数は機械に任せる。プリセットは並列数を指定せず、`cmake --build`はninjaの既定
（論理プロセッサー数＋2）、`verify`と`run-test`のCTestは論理プロセッサー数で動く。メモリーが
足りない機械では、構築を`CMAKE_BUILD_PARALLEL_LEVEL`、CTestを`CTEST_PARALLEL_LEVEL`で下げる
（例：`CMAKE_BUILD_PARALLEL_LEVEL=4 CTEST_PARALLEL_LEVEL=4 ./scripts/verify`）。

通常の共有UI変更はmacOSのネイティブ検査とiPadOSの構築・静的監査を優先する。
他OSを所有する作業、リリース前、そのOSでの問題発覚時は該当OSを追加検証する。
Androidは構築費用が大きいため、この条件に沿って検証する。

### 性能計測（ペン入力から表示まで）

描画性能の主指標は、実機でペン入力から画面表示までの時間（中央値とP95）であり、
ホバー中のブラシ輪郭と描画中のインクを分けて測る（[`docs/perf/CHARTER.md`](../perf/CHARTER.md)）。
性能の判断は、次の手順で得た数値で示す。ハイスピードカメラは最後の体感の確認だけに使う。

計測は、決まった軌跡の合成入力を再生しながら画面を取り込み、各フレームに映った輪郭の中心と
インクの先端が、何ms前の入力位置に当たるかを数える。軌跡の両端の静止区間で、ポインターと
描画の位置のずれを較正する。道具は`scripts/perf/pen-latency/`にある。

| 部品 | 役割 |
| --- | --- |
| `trajectory.py` | 全OS共通の軌跡（ホバーの往復、左から右への線）と、キャンバスに対する相対の再生計画。`speed_profiles`で1本の線の中の速さを変えられる |
| `windows_capture.cpp` | Windows。合成ペン入力（PT_PEN）とDXGI Desktop Duplication。時刻はQueryPerformanceCounter |
| `mutter_capture.py` | Linux（GNOME）。mutterのRemoteDesktopとScreenCast（PipeWire）。時刻はCLOCK_MONOTONIC。既定では、最初のモニターのフレームでキャンバスを探した後、別のScreenCastのセッションで帯を含む領域だけをリニアのDMA-BUFとして受ける。capsには`max-framerate=0/1`を付け、mutterの最小間隔の判定を外す。エリアのストリームは描画の後のアイドル時に記録されるので、mutterの合成の締め切りの見積もりに加わらない。フレームの時刻は、記録の時刻の直後の垂直同期の時刻とし、`DRM_IOCTL_WAIT_VBLANK`で読む。記録の時刻は、PipeWireのバッファーのヘッダーの時刻を`pipewiresrc`のLOGの出力から読んで求める。GStreamerの`basesrc`ではライブのソースの時刻が回ごとに置き直されるためである。`--stream monitor`ではモニター全体をフレームの中でblitするので、mutterの締め切りが2〜4ms早まり、計測される側の遅れが延びる。`--memory memfd`では、mutterのメインスレッドで画面の読み戻しのためにGPUの完了を待つ時間が生じ、その間は入力の事象がアプリへ送られない。どちらも診断用である。hostsのtargetでは`capture_memory`で受け方を指定する。`capture-meta.json`の`frame_time`が`presentation`の回に0以外の`capture_offset_ms`を使った場合は、`run.py`が止まる |
| `macos_capture.mm` | macOS。Quartzのマウスイベントと ScreenCaptureKit。時刻はmach_absolute_time |
| `capture_analyze.py` | 取り込み結果から、入力から表示までの時間を集計し、回ごとの中央値のばらつきを出す。速さごとの値と、速さが変わった直後の値も出す |
| `analyze.py` | WindowsのPresentMonの記録と時刻記録（`LIBREPAINT_LATENCY_LOG`）から、区間ごとの内訳を出す。ストロークの待ち行列から実際に dab を描くまでの時間も出す |
| `presentmon_command.py` | WindowsのPresentMonの引数とセッション名を組み立てる。WindowsのPowerShellなしで契約を確かめる |
| `surface_state.ps1` | Windows。対象が`surface_state`を`off`にしない限り（既定`light`）、端末の状態を記録する。`on`は計測の前・1秒ごとの計測中・計測の後に、熱ゾーンの温度、`% Processor Performance`、全体のCPU使用率、CPUを多く使う上位5プロセスを取る。`light`は5秒ごとの`Get-Counter`1回でCPUの2つだけを取り、温度と上位プロセスは計測の前後だけにする。`-WaitForProcessorPerformance`では、各回の起動前に`% Processor Performance`が75以上を2回続けるまで5秒ごとに読み、最大120秒で打ち切る |
| `thread_cpu.ps1` / `thread_cpu.py` | Windows。対象が`thread_cpu`を`on`にした回だけ、アプリのプロセスと各スレッドのCPU時間を500msごとに`threads.csv`へ書く。`thread_cpu.py`が合成入力の区間の前後で補間し、スレッドごとのCPU秒、GUIスレッドと描画スレッド、待ちの理由を出す |
| `power.ps1` / `power.py` | Windows。対象が`power`を`on`にした回だけ、`Win32_Battery`（残量%、`BatteryStatus`、`EstimatedRunTime`）と、使えるなら`root\wmi`の`BatteryStatus`（`RemainingCapacity` mWh、`DischargeRate` mW、`PowerOnline`）を1秒ごとに`power.csv`へ書く。`power.py`が合成入力の区間の平均の放電の速さ（mW）と放電量（mWh）を出し、ACにつながっていた回を`power_ac=1`として集計から外す |
| `run-surface.ps1`の待ち | `surface_state_wait`が`on`（既定）の回は、アプリの起動前に`surface_state.ps1 -WaitForProcessorPerformance`を別の`powershell.exe`で動かす。待ちの中は言語に依存しない`Win32_PerfFormattedData_Counters_ProcessorInformation`から`% Processor Performance`を読む。`-Out`は待ちでは不要（省略できる）。親は120秒に15秒を足した実時間で打ち切り、止まらない読み取りを`Stop-Process`で終わらせる。結果は`surface-state-wait.out`と`meta.txt`の`surface_state_wait_*`に残す |
| `presentation_check.py` | 表示時刻を通知する参照アプリの記録と取り込みを突き合わせ、取り込みの時刻を検証する |
| `presentation_inject.py` | 画面キャプチャを使わずに、Waylandの`wp_presentation`の表示時刻から遅れを求める。KWinでは録画が表示と別に描き直されるので、この道具で測る。`/dev/uinput`の仮想のペンタブレットで注入し、2点のホバーでキャンバスの位置を求めてから、ホバーと押した線を行ごとに描く。`REFERENCE_LOG`を書くアプリが対象で、回ごとに`inject.csv`と`result.json`が残る。`result.json`には、注入から表示までと、その内訳のアプリの受信までと受信から表示までが、ホバーとインクに分けて入る。`--librepaint`を付けると、実行ごとに空のホームと白い画像でLibrePaintを起動し、計測用ログ`probe.csv`の`present_*`の行から表示時刻を読む |
| 参照アプリ | 入力を受けたらすぐ描く最小のアプリ。`PenProbe.cs`（Windows）、`reference_app.py`と`wayland_reference_app.c`（Linux）、`macos_reference_app.m`と`macos_metal_reference_app.m`（macOS） |
| 記録用ライブラリ | ソースを変えずに画面への受け渡しを記録する`gl_swap_trace.c`（Linux、LD_PRELOAD）、`macos_gl_trace.m`（macOS、DYLD_INSERT_LIBRARIES）、GUIスレッドの呼び出し履歴を採る`stack_sampler.c`（Linux） |

取り込みの時刻と実際の表示時刻の関係は、OSごとに次のとおり確かめてある。

| OS | 確認方法 | 結果 | 扱い |
| --- | --- | --- | --- |
| Windows | 同じ回のPresentMonの表示時刻 | 中央値の差2ms以内。表示方式は取り込み中も変わらない | 補正なし |
| Linux（GNOME） | `presentation_check.py`で、試験アプリ`scripts/perf/wgpu-embed`のwp_presentationの通知と比べる | エリアのストリームで求めたフレームの時刻は表示時刻と一致する | 補正なし。hostsの`capture_offset_ms`は0にする |
| macOS | `macos_metal_reference_app.m`のpresentedTime | 差+0.5ms | 補正なし |

Windowsでは、計測対象を利用者の画面のセッションで動かすため、スケジュールされたタスクを
一度登録する。PresentMon（2.x）は計測機の`~/pen-latency/PresentMon.exe`に置く。
PresentMonは、短い固定のセッション名`LibrePaintPenLatency`で、起動中のアプリのプロセスIDを
対象に記録する。runnerは記録の前後に`logman`でそのセッションを止め、開始の有無、終了コード、
CSVと標準エラー・標準出力の大きさを`meta.txt`に残す（セッションは同時に約64までで、回ごとに
名前を変えると強制終了した回のセッションが残るため）。PresentMonが回の途中で止まることがある
ので、`meta.txt`には終了コードに加えて、runnerが止める前にプロセスが終了していたか
（`presentmon_exited_before_stop`）と開始・停止の時刻も残す。回ごとの`status.txt`はその回の
ディレクトリーにも書く。`meta.txt`には、起動時と取り込み前のタイマーの分解能、最前面の窓、
アプリの優先度と親和性も残す（L1（Windowsの約50msの遅れの原因の特定）で状態を決める要因を
比べるため）。

L1の仮説は、同じ版のまま環境変数で切り替える。変数がないときは通常の動作のままである。
`scripts/perf/hosts.json`のWindowsの対象に`env`を書くと、`run.py`が`request.json`に載せ、
`run-surface.ps1`がアプリの起動前に設定して`meta.txt`に`env.<名前>`として残す。

| 変数 | 仮説 | 値 | 効果 |
| --- | --- | --- | --- |
| `LIBREPAINT_L1_SWAP_INTERVAL` | H3（垂直同期） | 0または1 | サーフェスの交換間隔を上書きする |
| `LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION` | H5（ホバーの間引き） | 1 | 10msの移動イベントの圧縮を通さない（`tabletEventsDelay=0`はkritarcで設定する） |
| `LIBREPAINT_L1_OPENGL_RENDERER` | H7（フォークなし・ANGLEを使わないOpenGL） | `desktop`/`angle`/`auto` | kritarcの`OpenGLRenderer`を上書きする。正式版Qtの版は別の構築で測る |
| `LIBREPAINT_FRAME_PACING` | 表示の周期に合わせた描画 | `0`/`off`または`1`/`on` | `0`にすると、キャンバスの更新を要求ごとに出す元の動作に戻る。既定と`1`では、Windowsで`DwmGetCompositionTimingInfo`から表示の周期と次の垂直同期の時刻を読み、1周期に1回だけ、測った描画時間の分だけ前に更新を出す。描いている最中は、その前にストロークの更新を引き出す。周期を読めないOSとLinuxのWaylandでは、切り替えに関係なくペーサーを作らない。時刻記録に`pacer_arm`、`pacer_pull`、`pacer_pull_lead`、`pacer_pull_late`、`pacer_issue`、`dwm_timing`を出す。`pacer_pull_late`のxには、タイマーの期限より0.5msを超えて遅れた引き込みの遅れをマイクロ秒で出し、extraにはGUIスレッドが期限の時点でイベントループで待っていたとき0、GUIスレッドが作業中だったとき1を出す。`pacer_pull_lead`のxには、その引き込みを計画するときに期限より早めた量をマイクロ秒で出し、yにはその量の元にしたタイマーだけの起き遅れの標本の数を出す。リードはGUIスレッドが期限の時点でイベントループで待っていた引き込みの起き遅れだけのP90から求め、GUIスレッドが作業中だった引き込みの遅れは除く。`pacer_arm`のextraには、最後の垂直同期から目標までの周期の数を出し、発行の予定を組み直したときは-1を出す |
| `LIBREPAINT_FRAME_PACING_MARGIN_US` | 表示の周期に合わせた描画 | 0〜16000 | 描画の終わりの見込みと垂直同期の間に空ける時間をマイクロ秒で上書きする。既定は1000である |
| `LIBREPAINT_FRAME_PACING_TEST_PERIOD_US` | 表示の周期に合わせた描画の検査 | 正の整数 | 指定した周期をマイクロ秒で持つ擬似の垂直同期を単調時計の上に作り、周期を読めないOSでもペーサーを動かす。開発機でメモリの検査ツールを使ってペーサーを検査するために使う。LinuxとmacOSで表示の周期を読むようになったら削除する |
| `LIBREPAINT_CANVAS_CHILD_WINDOW` | キャンバスの子ウィンドウ | `0`/`1` | OpenGLのキャンバスをQOpenGLWidgetの代わりにネイティブの子ウィンドウへ描く。子ウィンドウは`KisOpenGLChildWindowCanvas`が持ち、`KisCanvasSurfaceWindow`がそのサーフェスになる。LinuxのWaylandとAndroidでは、この子ウィンドウのキャンバスを更新が届くとすぐに描く。1回のイベントループのターンで届いた複数の更新は1回の描画にまとめ、フレームコールバックとペーサーを待たない。交換間隔は0にする。AndroidとLinuxのWaylandとWindowsではこの経路が既定であり、`0`でQOpenGLWidgetの経路にする。ほかのOSでは変数のないときにQOpenGLWidgetの経路を使い、`1`でこの経路にする。Androidではこの切り替えが有効なときに`QT_ANDROID_SURFACE_CONTAINER_TYPE=0`を設定し、子ウィンドウを独自の`SurfaceView`にする。Qt 6.12は2つ目以降のウィンドウに`TextureView`を選び、そのサーフェスは直接のEGLのフレームを提示しない。表示時刻の記録は子ウィンドウ自身のEGLサーフェスに付ける。iOSではこの切り替えを用意しない。macOSとLinuxのWaylandでも子ウィンドウのキャンバスを計測して既定にした時点でこの切り替えとQOpenGLWidgetの経路を削除する |
| `LIBREPAINT_ANDROID_FRONT_BUFFER` | 接触中の前面バッファー | `0`/`1`/未設定 | Androidの子ウィンドウのキャンバスは、ペンかマウスを押したブラシの描線の間だけEGLサーフェスを単一バッファーに切り替え、描線を離すと裏のバッファーへ戻る。未設定と`1`で有効になり、`0`で交換の経路に戻る。この切り替えはAndroidでだけ働く。切り替えでは面の属性を変えた後にキャンバス全体を描き、その後に1回交換する。描線の終わりには、更新がなくても裏のバッファーへ戻す描画を1回要求する。面の作り直し、大きさの変更、非表示では単一バッファーの状態と交換を飛ばす指定を初期化する。切り替えに失敗した起動は交換の経路を使い続け、印を残す。裏のバッファーへ戻せない場合は面を作り直す。描線の判定は同期の更新を使うストロークを数えず、ブラシの描線の開始と終了だけを数える。前面バッファーに描く間も、窓へ書くのは中間のフレームバッファーからの1回の転送だけであり、輪郭と装飾は中間のフレームバッファーに描く |
| `LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE` | 接触中の前面バッファーの墨の欠けの検査 | 1 | 有効なときだけアプリが自分のキャンバスの面を`PixelCopy`で読み、描いた軌跡の点にインクがあるかを記録する。接触中と描線を離した後の両方を読み、接触中の各回では前の回にあった点が残っていることを確かめる。切り替えた直後の読み出しでは、描いた点のほかが切り替え前のキャンバスと一致することも確かめる。`LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE`が有効な起動では、接触の終わりに、通常の方式へ戻る前の窓と中間のフレームバッファーを`glReadPixels`で読み、違う画素の数を`android_front_buffer_diff_pixels`に記録する |


`LIBREPAINT_LATENCY_LOG`がある起動では、コンテキストとGPUオブジェクトの回数を`probe.csv`の印で数える。`gl_make_current`と`gl_done_current`はアプリが呼んだ回である。`gl_make_current`のextraは、bit 1が既にcurrent、bit 2がキャンバスのロック、bit 4が元のコンテキストへの復帰を表す。`gl_done_current`のextraは、bit 1が元のコンテキストがない場合の`doneCurrent`を表す。Qtの中の`makeCurrent`は印を置けないため、`paintgl_begin`を描画の1回、`canvas_about_to_compose`を合成の1回として数える。`gpu_texture_create`/`destroy`/`image`、`gpu_buffer_create`/`destroy`/`allocate`、`gpu_fbo_recreate`、`gpu_sync_create`/`destroy`は、GPUメモリーとオブジェクトの作成・破棄である。カラーセレクタは`color_selector_update`と`color_selector_paint`で数える。`analyze.py`は`gpu_objects`の1行に、フレーム数、フレームあたりの`make_current`と`done_current`の回数、内訳、GPUオブジェクトの回数を出す。

`selectSurfaceConfig()`が選んだrendererと、最初のフレームの検査の結果と、印で飛ばしたrendererは、標準エラーに1行ずつ出し、`LIBREPAINT_LATENCY_LOG`の`probe.csv`にも`l1_renderer_selection`（x=選んだrenderer、y=候補の数、extraのbit 1が明示の選択）、`l1_renderer_skipped`（x=飛ばしたrenderer）、`l1_first_frame_check`（x=検査したrenderer、y=1が合格）として残す。`selectSurfaceConfig()`は`KisUsageLogger`の初期化より前に走るため、計測の起動ではsysinfoのログに残らない。WindowsのGUIのアプリはコンソールがないとQtのログをデバッガーに送るため、`LIBREPAINT_LATENCY_LOG`がある起動では`QT_FORCE_STDERR_LOGGING=1`を設定し、標準エラーを`app.err`に残す。`analyze.py`は`renderer_selection`の1行にまとめる。

切り替えのコードは`libs/global/KisL1Switches.h`がまとめる。L1の切り替えの削除の条件は
L2（Windowsの遅れを直す）で既定にするか、L1の比較が終わった時点で削除する。Windowsの
`meta.txt`の`env.*`は、集計で回ごとの切り替えを確かめるために使う。計測の開始時に
アプリが最前面でなく（`app_foreground_capture=False`）、合成入力の区間の`frame_swapped`
が表示の間隔から見た回数の80%未満の回は、覆われた窓が間引かれて入力に追従していない。
`capture_analyze.py`はこれを`presentation.ratio`と`excluded`に残し、`run.py`がすべての
指標の集計から外して表に「left out」の数を出す。

`hosts.json`のWindowsの対象には、`env`とは別に`kritarc`を書ける。値はkritarcの
空のグループ（最初の`[Group]`より前）のキーで、L2（Windowsの遅れを直す）の
`useMaximumFrameLatencyOne=false`のように隠し設定を回ごとに変えるために使う。
`run.py`が`TARGET_KRITARC`に載せ、`run-surface.ps1`がアプリの起動前にキーを書き、
`kritarc-before.txt`に元のファイルを控えて、アプリの終了後に必ず戻す。`meta.txt`には
`kritarc_original.<キー>`（元の値、なければ`absent`）、`kritarc_override.<キー>`、
`kritarc_restored`を残す。LinuxとmacOSの対象にも`kritarc`を書ける。そのキーは、
シナリオのkritarcの同じ名前のキーを置き換えて、その対象の回だけに書かれる。予測の線の
`useStrokePrediction`のように、同じ機器の2つの対象で1つの設定だけを変えて比べるときに使う。
対象が`useStrokePrediction`を書かない場合は、`run.py`が`false`を書く。Windowsでは機器のkritarcを書き換えるので、2026-12-02の計測では、前の実験で残った`useStrokePrediction=true`が既定の状態の計測に効いていた。予測の線は全環境で既定が有効で、計測の道具は主指標を確定の線だけで測るために予測を無効にして測る。
Windowsの`meta.txt`には、復元の後に
アプリがkritarcへ残した値（`kritarc_after.canvasState`、`kritarc_after.OpenGLRenderer`、
`kritarc_after.useOpenGL`、`kritarc_after.useMaximumFrameLatencyOne`）と、アプリの標準出力・
標準エラーの大きさ（`app_log_bytes`、`app_err_bytes`）も残す。アプリの標準出力と標準エラーは
回のディレクトリーの`app.out`と`app.err`に取る。キャンバスが描き直されない回は、
`canvasState`とアプリのログが、OpenGLの起動に失敗したのか更新の経路が止まったのかを分ける。
回の前に実際に効いていた`[General]`の`newOutlineStyle`と`fpsLimit`は
`kritarc_effective.<キー>`に残す（シナリオのkritarcはWindowsのrunnerが書かないため、
想定ではなく実際の値を残す）。

キャンバスの更新の経路は、時刻記録の次の印で追う。`outline_request`は輪郭の更新の要求、
`outline_state`はその要求の終わりの状態（extraのbit 1が輪郭を持つ道具、bit 2がPaintOp
プリセットがある、bit 4が輪郭の矩形が空でない、bit 8が前の輪郭の矩形が残っている、bit 16が
色のプレビューの矩形がある）、`canvas_outline_doc`はキャンバスのウィジェットに切り取った後の
矩形（x/yが幅と高さ、extraのbit 1が文書の矩形が空）、`canvas_outline_wdg`はキャンバスの
ウィジェットの大きさ（x/y）と切り取りの結果（extraのbit 1が空、bit 2が可視）、
`canvas_update_dispatch`と`canvas_update_issued`は`KisCanvas2`が更新を出した回
（`canvas_update_issued`のx/yはウィジェットの大きさ、extraのbit 1は更新の矩形が空）、
`canvas_widget_update_request`は`KisOpenGLCanvas2`が`QWidget::update`を呼んだ回
（x/yが矩形、extraの1が画像、2が装飾）、`canvas_paint_event`はQtが届けた描画イベント
（x/yが矩形、extraのbit 1が可視、bit 2が最小化、bit 4が前の`updateRect`が残っている）、
`canvas_initialize_gl`と`canvas_resize_gl`はOpenGLのキャンバスの初期化と大きさの変更、
`canvas_about_to_compose`はQtがバッキングストアの合成を始める前の時刻を表す。
`analyze.py`はこれらを`canvas_path`の1行（回数とextraの内訳）にまとめる。
`canvas_swap`は`paintgl_end`から`canvas_about_to_compose`まで（Qtの合成の準備）と、
そこから`frame_swapped`まで（WindowsのdesktopのOpenGLではWGLの`SwapBuffers`、ANGLEでは
EGLの交換）に分ける。desktopとANGLEのCPUの差が交換の前後どちらにあるかを読む。ストロークが始まらなかった回は、`stroke_begin`のextra
（bit 1が編集できるノード、bit 2が描けるノード、bit 4がPaintOpプリセットがある）で、
押下が届いていないのか、層が描けないのかを分ける。

焦点とツールの状態は、次の印で追う。`qt_event`はFocusIn（x=1）、FocusOut（2）、
TabletPress（3）、TabletRelease（4）、MouseButtonPress（5）、MouseButtonRelease（6）、
Enter（7）、Leave（8）を記録し、yが有効なツールのモード（`KisTool::ToolMode`、ツールが
なければ-1）、extraのbit 1がポインターがキャンバスの中にある、bit 2がマウスのイベントを
抑止している、bit 4が`KisShortcutMatcher`がポインターの進入を見た（`cursorEntered()`）、
bit 8がすべてのactionを外から抑止している、bit 16がポップアップが登録されていることを
表す。TabletPressは、イベントを見た時点の行と、ポップアップの判定を越えて
`buttonPressed()`を呼ぶ直前の行の2回を記録し、後の行のextraのbit 32が1になる。bit 32の
行がない押下は、ショートカットの照合に届いていない。
`outline_gate`は輪郭の要求ごとに、xが表示のズーム、yが実効の物理ズーム、extraのbit 1が
輪郭を持つ道具、bit 2が`isOutlineEnabled()`、bit 4が`isOutlineVisible()`、bit 8が設定の
輪郭の様式が見える、bit 16がホバーのモード、bit 32が描画のモード、bit 64が描画中に輪郭を
出す設定、bit 128がジェスチャーのモードを表す。`tool_action`はツールのactionが有効（extra=1）
または無効（0）になったことを、xに`KisTool::ToolAction`の値、yに有効なツールがあったかで
残す。`analyze.py`はこれらを`focus_gate`の1行（`qt_event`の種類・モード・extraの内訳、
bit 32の行の数、`outline_gate`のextraの内訳とズーム、`tool_action`のactionと有効・無効の数）
にまとめる。

`KisInputManager`は、キャンバスに届いたTabletPressをポインターが内側にある証明として扱い、
`containsPointer`がfalseのときは`KisShortcutMatcher::enterEvent()`を呼んでから
`buttonPressed()`を呼ぶ。Enterが正常に届いた回は`containsPointer`が既にtrueなので動作は
変わらない。Enterを落とした回でも、押下から1回でツールのactionが戻る。この復帰はQ4（フォークを
やめ、全プラットフォームで正式版の同じQtにする）の前段の実験で、正式版Qtで止まらないことを
1セッション（10回）で確かめた後に削除する。
`run-surface.ps1`は`PenInject.cs`が最初のサンプルの直前に取った最前面の窓
（アプリでなければ`SetForegroundWindow`を1回やり直す）を`foreground_inject_start`として
`meta.txt`に残し、`capture_analyze.py`が`foreground_inject`と`inject-foreground`に出す。
これで、取り込みの開始時に最前面だったこと（`app_foreground_capture`）と、入力の直前にも
最前面だったことを分けられる。取り込みを使う計測では`windows_capture.exe`が計画を独自に
再生し`PenInject.cs`を通らないため、`run-surface.ps1`が`Invoke-Capture`の直前に最前面の窓を
同じ形式で書き、取り込みを使わない計測では`PenInject.cs`の値を使う。

回ごとの端末の状態は`surface_state.ps1`が記録する。記録は対象ごとに切り、既定は`light`とする
（2026-11-11 05:04 の計測で、`on`の1秒ごとの WMI の採取が `% Processor Performance` を 42〜50% に下げ、
採取側の WmiPrvSE が上位プロセスに毎秒現れたため）。`hosts.json`のWindowsの対象の
`surface_state`で切り替え、`off`にすると記録しない。`on`は熱ゾーンの温度（`root/wmi`の
`MSAcpi_ThermalZoneTemperature`の最大値）、`% Processor Performance`、全体のCPU使用率、
CPUを多く使う上位5プロセスを、計測の前・1秒ごとの計測中・計測の後に取る。`light`は
`Get-Counter`を5秒ごとに1回呼び、CPU使用率と`% Processor Performance`だけを取る
（温度と上位プロセスは計測の前後だけ）。カウンターのパスは、Perflib の英語（`009`）と
現在の言語（`CurrentLanguage`）の同じ番号の名前から組み立てる。解決したパスは
`surface-state.paths.txt`に残す。
値は回のディレクトリーの`surface-state.csv`と`meta.txt`の`surface_state_*`に残す
（`surface_state_mode`、`surface_state_during_max_temp_c`、
`surface_state_during_min_processor_performance_pct`、
`surface_state_during_max_total_cpu_pct`、`surface_state_during_mean_total_cpu_pct`、
`surface_state_top_process`、計測の前後の値）。`on`のカウンターは言語に依存しない
`Win32_PerfFormattedData_*`のクラスから取る。1秒ごとの採取は別の`powershell.exe`で動かす。
`run.py`は同じ対象の並びで、中央値が前の回から10%以上変わった回、または
`during_max_temp_c`が5℃以上、`during_min_processor_performance_pct`が10ポイント以上、
`during_max_total_cpu_pct`が10ポイント以上変わった回に`marked:`の印を付け、
`== environment changes`に並べる（判定は変えない）。

`surface-state.csv`の各行には、`Win32_Battery`の`BatteryStatus`と
`EstimatedChargeRemaining`、有効な電源プランの名前、バッテリー節約機能の状態も残す。
`BatteryStatus`が2の行では、システムがAC電源に接続している。`run.py`は、計測中の行に
2以外の`BatteryStatus`を含む回を集計から外し、
`ANOMALY run measured without AC power: ...`を標準エラーに書く。そのような回が2回
続いたときは、終了コード6で計測を止める。電源の列を追加する前の形式の
`surface-state.csv`の回は、電源の状態の判定を省いて集計へ残す。

CPUの比較では、`hosts.json`のWindowsの対象に`thread_cpu`を`on`と書くと、
`thread_cpu.ps1`がアプリのプロセスとスレッドのCPU時間（`Process.TotalProcessorTime`と
`ProcessThread.TotalProcessorTime`。WindowsのProcessとThreadの性能カウンターと同じ値）を
500msごとに`threads.csv`へ書く。時刻はQueryPerformanceCounterで、`inject.csv`と同じ時計である。
`thread_cpu.py`が合成入力の区間の前後で補間し、スレッドごとのCPU時間、プロセスの合計、
GUIスレッド（`main_thread`）と描画スレッド（`paintgl_thread`）の時間、待ちの理由の回数を出す。
`analyze.py`は`thread_cpu`の1行を出し、`run.py`は`== thread CPU (input interval)`に
対象ごとの中央値を出す。既定は`off`で、CPUの比較の両方の対象だけ`on`にする。

電力の比較では、`hosts.json`のWindowsの対象に`power`を`on`と書くと、`power.ps1`が
アプリの起動前から終了後まで、`Win32_Battery`の`EstimatedChargeRemaining`、
`BatteryStatus`、`EstimatedRunTime`と、`root\wmi`の`BatteryStatus`が使える場合は
`RemainingCapacity`（mWh）、`DischargeRate`（mW）、`PowerOnline`、`Charging`、
`Discharging`を1秒ごとに`power.csv`へ書く。時刻はQueryPerformanceCounterで、
`inject.csv`と同じ時計である。`power.py`が合成入力の区間の
平均の放電の速さ（`rate_mw`）と放電量（`energy_mwh` = `rate_mw` × 区間の秒 ÷ 3600）を出し、
残量の差（`remaining_mwh_delta`）と残量%の差（`charge_pct_delta`）も併記する。
`root\wmi`が使えない回は残量%と`BatteryStatus`だけで、`rate_mw`と`energy_mwh`は出さない。
`meta.txt`の`power_ac`は、`PowerOnline`が真、`Charging`が真、または`BatteryStatus`が
2（AC）か6〜9（充電中）のサンプルが1つでもあったとき1になる。`run.py`は`power_ac=1`の回を
電力の中央値から外し、`== battery power (input interval)`に外した回数を出す。既定は`off`で、
電力の比較の両方の対象だけ`on`にする。

電池だけで測るときの手順は次のとおり。

1. SurfaceのACを外し、電池だけで動かす。`power_ac=1`の回は集計から外れるため、ACの回と
   混ぜない。開始は充電100%前後とし、80%を切ったら止めて、その旨を記録する。
2. 画面の明るさ、表示（2736×1824@59）、起動するアプリ、`kritarc`を回の間で変えない。
   ほかのアプリを閉じ、`surface_state_wait`（既定`on`）で`% Processor Performance`が
   75%以上を2回続けるまで待ってから始める。
3. 比べる2つの対象の`hosts.json`に`power: "on"`を書き、変更後の対象の`before`に変更前の
   対象を書いて、同じセッションの中で交互に各5回測る。
4. 回ごとの放電の速さ`rate_mw`を測った順に組にし、差の平均の95%信頼区間で比べる。区間が0を
   またぐ場合は各10回まで増やす。`run.py`の組の比較はシナリオの指標だけを扱うので、放電の
   速さの区間は、集計のJSONにある回ごとの`power`の値から求める。`analyze.py`の`power`の1行と、
   `run.py`の`== battery power (input interval)`の中央値は目安として読む。ACの回、`power.csv`の
   ない回、`rate_mw`のない回は比べない。

SRUM（`powercfg /srumutil`）は、アプリごとのエネルギー推定を一定の長い区間（分〜時の粒度）で
記録するため、1回の入力区間（約33秒）の前後差として切り出せず、実行中の変化も追えない。
この計測では使わず、`power.csv`の1秒ごとの放電の速さを主にする。`EstimatedRunTime`は
分単位で粗く、`EstimatedChargeRemaining`は1%刻みなので、どちらも補助にだけ使う。

各回の起動前には、`surface_state.ps1`の待ち（`-WaitForProcessorPerformance`）で
`% Processor Performance`が75以上を2回続けて示すまで待つ（5秒ごとに1回、最大120秒。
既定で有効）。読み取りは言語に依存しない`Win32_PerfFormattedData_Counters_ProcessorInformation`
から行う。待ちは`run-surface.ps1`が別の`powershell.exe`で動かし、120秒に15秒を足した
実時間で止まらなければそのプロセスを終了する。2026-11-11の最初の待ちでは、呼び出しが
必須だった`-Out`を渡していなかったため、隠れたコンソールがパラメーターの入力待ちで止まり、
120秒の打ち切りまで届かなかった（runnerは36分進まなかった）。`-Out`は待ちでは不要にし、
呼び出しでも渡す。1回の読み取りが返らない場合にも備え、待ちをrunnerと同じプロセスで
動かさない。2026-11-11の`q4-cpu`では、
回によって`% Processor Performance`が42〜50%に落ち、同じ設定の回でも遅れが比較できなかった。
待ちの有無は`hosts.json`のWindowsの対象の`surface_state_wait`で切り、`off`のときは待たない
（待ちの効果を測る比較用）。待った結果は`meta.txt`の`surface_state_wait`（`ready`/`timeout`/`unavailable`/`off`）、
`surface_state_wait_seconds`、`surface_state_wait_min_pct`、`surface_state_wait_source`
（`wmi`）、`surface_state_wait_timed_out`（親が打ち切ったとき`process`）に残し、`run.py`は
`== device recovery waits`に回数を出す。計測中の最小が70%未満だった回は、`run.py`が
`== device state below 70% (left out)`に回の名前と値で並べ、集計から外して表に
`N run(s) left out: processor performance below 70% during the run`と出す
（`surface_state`が`off`の回は値がないため、この判定をしない）。`surface-state.csv`の
`processor_performance_pct`が0以下の値は読み取りの失敗として扱い、最小値から除く
（2026-11-11 08:54:44の回は55回中1回が0で、181と180の間、全体のCPU使用率は14%だった）。
失敗した読み取りがあった回は集計に残し、`run.py`は`== device state readings missing (kept)`に
回の名前と失敗した回数、表に`N run(s) with a failed processor performance reading (kept)`と出す。

描画の周期は`paint_cycle`の1行で追う。`paint_interval`は`paintgl_begin`の間隔（4ms未満、
8ms未満、12ms未満、16ms未満、16ms以上の内訳付き）、`present_interval`はPresentMonの
`TimeInQPC`の間隔、`display_period_ms`は表示の変化の間隔の中央値である。`paint/display`と
`present/display`は、表示の変化1回あたりに描画と受け渡しが何回あったかを表す。
`phase`は、直前の表示の変化から`paintgl_begin`までの時間を表示の周期で割った値で、
`concentration`（0が一様、1が同じ位相）と10個の区間のヒストグラムを添える。
`present_modes`はPresentMonの表示方式の回数、`until_displayed`は`MsUntilDisplayed`の分布である。
`gpu_time`はPresentMonの`MsGPUTime`、`gpu_busy`は`MsGPUBusy`の分布で、どちらも入力の種類
（hover/contact）ごとに出す。L2の「CPUと電力を悪化させない」条件では、CPUは`counters.csv`の
プロセスの`% Processor Time`、GPUは`gpu_time`と`gpu_busy`、受け渡しの間隔は`present_interval`を
回ごとの中央値で比べる。

表示の正しさ（L2（Windowsの遅れを直す）の前段）は、試験画像
`build/perf/l2-display-check.png`をLibrePaintで開き、100%と400%の画面を
`windows_capture.exe --snapshot-frame`で取り込んで、元の画像と比べる。

```sh
# Surfaceへ送るのは run-remote.sh が行う。DISPLAY_CHECK_IMAGEはSurface上のパス
CAPTURE_TOOL=/path/windows_capture.exe \
TARGET_DISPLAY_CHECK='{"image":"C:\\Users\\masato\\pen-latency\\l2-display-check.png"}' \
  scripts/perf/pen-latency/run-remote.sh <host> LibrePaint 1 '<LibrePaint.exeのパス>' <出力先>
# 取り込んだ display-100.bmp / display-400.bmp を比べる（開発機）
scripts/perf/pen-latency/display_check.py <出力先>/<回> --image build/perf/l2-display-check.png
```

`run-surface.ps1`は窓を最大化し、Ctrl+0で100%にし、Ctrl+=を4回送って400%にする
（`krita_default.shortcuts`の`zoom_to_100pct`と`view_zoom_in`）。ズームは画像の中央を
保つので、100%と400%のどちらも画像の中央が画面の中央に来る。`meta.txt`に
`display_check_foreground_100/400`、`display_check_window=maximized`、
`display_check_anchor=image-center`を残す。

`display_check.py`は、画面全体の取り込みから、元の画像の色（色の帯、グレーの段、
線の格子）が続く矩形をキャンバスとして見つけ、その中だけを比べる。見つからない場合は
画面全体を比べる。倍率は線の幅から求め、線が見えない場合はグレーの段か色の帯の幅から
求める。色の帯とグレーの段の差が8bitで8階調以下、1pxの線が残る（線の幅が元の画素の
0.5〜2.5倍、コントラストが128以上、遷移が8回以上）、隣り合う色の遷移の幅が
`max(2, 倍率×1.5)`px以下であることを合格とする。100%と400%の両方が合格したときだけ
終了コードは0になる。

```sh
# 計測機で一度だけ（管理者のPowerShell）
powershell -NoProfile -ExecutionPolicy Bypass -File setup-surface.ps1
# 開発機から。windows_capture.exeはMinGWで構築する（ファイル先頭の構築手順）
CAPTURE_TOOL=/path/windows_capture.exe \
  scripts/perf/pen-latency/run-remote.sh <host> LibrePaint 5 '<LibrePaint.exeのパス>' <出力先>
scripts/perf/pen-latency/capture_analyze.py <出力先>/LibrePaint-*
scripts/perf/pen-latency/analyze.py <出力先>/LibrePaint-*
```

LinuxとmacOSでは、計測対象を毎回新しいホームと設定で起動し、終了させる。
macOSでは`CFFIXED_USER_HOME`で利用者の設定を変えずに起動し、開発シェルの変数は渡さない。
macOSの取り込みと入力には、実行する端末アプリへ画面収録とアクセシビリティの許可が必要。
取り込みは計測対象アプリのウィンドウだけを対象にし（`macos_capture --window-pid`）、画面全体は取り込まない。

インクの端は、1列に`--dense`個以上の濃い画素がある列の右端として検出する。ブラシの輪郭の輪は黒で、1列に濃い画素が12個あるため、既定の`--dense 6`では輪もインクの列に数えられる。動いている区間では輪がインクの先に出るので、インクの遅れが短く出る。輪を外す値はブラシが取り込みの画素で占める高さの4分の3に当たり、2026-11-23の計測用のブラシではmacOSが18、Linuxが12、Windowsが16である。macOSとLinuxのtargetは`capture_dense`で、Windowsのtargetは`env`の`LIBREPAINT_CAPTURE_DENSE`で指定する。`run.py`では、参照アプリでないtargetにこの指定がないと、計測を起動せずに止まる。輪を含めて比べる計測では、指定の代わりに`capture_dense_off`へ理由の文字列を書く。同じ軌跡で輪を外すと、主指標はmacOSで12.1msから26.6ms、Linuxで10.6ms、Windowsで13.7ms増えた。輪を含む値は、予測なしのインクの遅れを短く見せる。

インクの較正では、各静止区間の終わりの線の端とペンの位置の差を求め、その中央値を補正量にする。静止中に予測線が線の端に残ると、その区間の差だけがペンより先に出て、中央値も動く。2026-12-02のWindowsでは、残った予測線によって補正量が回ごとに3.6〜50.6pxに変わり、インクの中央値が5〜40msの間で揺れた。残りのない回では、静止区間どうしの差の幅は7px以内である。`capture_analyze.py`では、幅が10pxを超える回を`ink dwell offsets disagree`として集計から外す。`run.py`では、その回の後に`ANOMALY`行を標準エラーへ書いて、終了コード3で止まる。ホバーの輪郭の中心は予測線で動かないので、ホバーの較正はこの検査の対象外である。

キャンバスが透明の市松模様を出していると、取り込みのインクの検出は0件になる。`run.py`では、インクの検出が0件の回と、変更前の対象の同じ組の回の半分未満の回を`ANOMALY`行として標準エラーへ書き、終了コード3で止まる。組は、集計と比較が使う回の並びの同じ位置で選ぶ。除外された回があっても、残った回どうしを同じ組として比べる。`--analyze-only`でも集計の後に同じ検査をして、同じ終了コードを返す。取り込みの`capture.csv`がない回は従来どおり失敗と再試行の扱いとし、この検査の対象から外す。

```sh
# Linux（デスクトップにログインしたセッションで）
scripts/perf/pen-latency/run-linux.sh <名前> 5 <作業ディレクトリー> <出力先> -- <アプリのコマンド>
# macOS（macos_capture.mmをclang++で構築しておく）
MACOS_CAPTURE=/path/macos_capture \
  scripts/perf/pen-latency/run-macos.sh <名前> 5 <作業ディレクトリー> <出力先> -- <アプリのコマンド>
```

`run-linux.sh`は各回の前に`org.gnome.ScreenSaver.SetActive false`で消えた画面を起こす。
GNOMEは、アイドル時間（既定300秒）の後に画面が消えている間と、画面がロックされている間、
画面収録の作成を`Session creation inhibited`で拒否する。起こしても画面が有効なまま（ロック）の
ときは、`the screen is locked or blanked and cannot be woken; unlock it at the machine`を
出して止まる。

`run-linux.sh`と`run-macos.sh`は、既定のkritarcを空のグループ（最初の`[Group]`より前）に
書く。LibrePaintの`KisConfig`と`KisImageConfig`は`KConfigGroup::group(QString())`を読むため、
`[General]`に書いた`newOutlineStyle`、`fpsLimit`、`newCursorStyle`は効かない（2026-11-09以前の
Linuxの計測はこの状態で、設定は既定のままだった）。`run.py`はシナリオの`General`のキーを
空のグループのキーとして書き出す。

複数の機器と対象をまとめて計測するときは、`scripts/perf/run.py`を使う。シナリオ
（`scripts/perf/scenarios/*.json`）が軌跡、設定、回数、悪化と判定する差を定め、
手元の機器の設定（`scripts/perf/hosts.example.json`を写した`build/perf/hosts.json`。Git の管理外）が
各機器への入り方、対象の起動方法、取り込みの補正値を定める。各回で対象を交互に1回ずつ測り、
集計をJSONに保存し、基準の集計と比べた判定の表を出す。判定が`check`の行があると終了コードは1になる。
すべての機器に入れる1台（WindowsとLinuxにはssh、macOSはその機器自身）で実行する。
シナリオの`rest_seconds`（既定0）は、Windowsの対象の回と回の間の休みの秒数である。各回の後
（失敗した回も含む）にその秒数だけ待ち、最後の回の後は待たない。`run.py`は、シナリオの
`warmup_runs`回（既定0）を集計せずに測り、使える回が`runs`に達するまで対象ごとに回を足す。
変更前と変更後の組の対象では、比較の結果が出ないあいだ、`max_runs`に達するまで
両方の対象に回を足す。`max_runs`の既定値は`runs`である。開始の上限は
`warmup_runs + 2 × max_runs`回で、値のない回は使える回と数える。計測機の出力ディレクトリーは
丸ごと取り込むため、中断した前回の計測が取り込まれずに残した回が混ざる。`run.py`は、この計測で
測っていない回のディレクトリーを、終了時に`<計測結果>/_unmeasured/<機器>/`へ移す（消さない）。

```sh
scripts/perf/run.py --scenario scripts/perf/scenarios/pen-light.json --hosts build/perf/hosts.json \
  --label <名前> [--only windows,linux] [--baseline <前回の集計.json>] [--summary docs/perf/results/<名前>.json] \
  [--baseline-out docs/perf/baselines/<名前>.json]
scripts/perf/run.py --scenario ... --hosts ... --analyze-only <計測結果のディレクトリー>
```

計測と自動の確認は、実行のたびに`build/perf/events.log`へ出来事を1行ずつ追記する
（`run.py`と`check.py`の`--events`で変える）。行は「時刻（ISO 8601、秒まで）<TAB>種類<TAB>ラベル<TAB>対象<TAB>回<TAB>詳細」で、
1行を書くたびにファイルを閉じる（`tail -F`で追える）。種類は`run-start`（計測の組の開始）、
`target-start`、`target-done`（成功。詳細に状態とホバー・インクの中央値）、`target-failed`
（詳細に`status.txt`の最後の行）、`target-abandoned`（下の打ち切り）、`rest`（回と回の間の
休みの開始。詳細に秒数）、`settle`（回ごとの窓の判定。詳細に窓の範囲、集計対象の回数、
判定単位ごとのばらつき、変更前との差と95%信頼区間、比較の結果が出たかどうか、上限で止めた理由）、`step`（自動の確認の
手順の開始と終了。詳細に手順の名前）、`step-timeout`、`run-done`（終了コード）である。
同じ対象で、同じ理由（`status.txt`の最後の行の`failed: `から後ろ）の失敗が2回続いたら、
`run.py`はその対象の残りの回を回さずに`target-abandoned`を書き、ほかの対象は続ける。
`run-surface.ps1`は`%LOCALAPPDATA%\kritacrash.log`の「Error occurred on」の件数を回の前後で比べ、
増えた回を`crash log grew during the run`として失敗にし、この失敗が2回続いたときは`run.py`が
終了コード7で計測を止める。
すべての対象を打ち切ったら計測の組を終える。自動の確認の各手順は、`run-surface.ps1`が
600秒の見張りとは別に上限を持つ（クリップボード60秒、タブ60秒、日本語配列60秒、ちらつき180秒、
ペンの各項目120秒）。上限を超えた手順は`status.txt`に`step <名前> end timeout`と記録し、
アプリを止めずに次の手順へ進む（設定の画面が開いたままなら閉じる）。`run-remote.sh`は実行中に
`status.txt`の新しい行を`status: <行>`として返し、`check.py`が`step`の行を`events.log`に写す。

判定の規則：

- 比較する対象は、同じ機器、同じ窓とキャンバスの大きさ、同じ設定で交互に計測する。
- 各対象の最初の`warmup_runs`回（`pen-light.json`は1回）は、起動と描画の準備のために測るが
  集計しない。失敗した開始はwarm-upを消費しない。
- 集計には、warm-upを除いた使える回（終了状態が0で、計測中の`% Processor Performance`が70%を
  下回らず、ほかの窓を測っていない回）の直近`runs`回（窓）を使う。窓に入らなかった回は集計の
  JSONに残し、`in_window`で区別する。窓は直近の連続した回であり、ばらつきの小さい窓を選び直さない。
- 変更の効果は、変更前と変更後を交互に測って判定する。機器の設定で変更後の対象の`before`に
  同じ機器の変更前の対象の名前を書く。`run.py`では両方の対象の集計対象の回を測った順に組にし、
  判定単位ごとに、回ごとの中央値の差の平均について95%信頼区間をtの分布で求める。判定単位は
  シナリオの各指標で、Windowsのホバーも状態で分けずに全回で組にする。旧版と新版では
  ホバーの状態が分かれることがあり、状態ごとに組にすると組がそろわず、`max_runs`まで回が
  足されるためである。差は変更後から変更前を引いた値で、
  どの指標も小さいほど良い。区間の全体が0より小さければ改善、0より大きければ悪化とし、悪化の行は
  判定を`check`にする。区間が0をまたぐあいだは、集計対象の回が`max_runs`に達するまで
  両方の対象に回を足す。`pen-light.json`の`max_runs`は10回である。達しても0をまたぐ判定単位は
  改善を確かめられなかったものとし、注記に`not shown`と書き、集計のJSONと基準の
  `settle.unsettled`に残す。変更前と変更後の組に入らない対象は、`runs`回で止める。
- 回ごとの中央値のばらつきは、最大と最小の差を中央値で割った値である。ばらつきは表に出し、
  回を足す条件と判定には使わない。
- 1つの対象の開始の上限は、warm-upと失敗の回を含めて`warmup_runs + 2 × max_runs`回である。
- 集計対象の回が`runs`以上になった後の回ごとに、`settle`のイベントに窓の範囲、集計対象の
  回数、判定単位ごとのばらつき、変更後の対象では変更前との差と95%信頼区間、比較の結果が
  出たかどうか、上限で止めた理由を書く。
- 各回の取り込みは、キャンバスの大きさ、フレームの大きさ、倍率、リフレッシュレートを
  `canvas.json`（Linuxは`capture-meta.json`）に残す。`run.py`はこれを回ごとの`conditions`
  として集計し、窓の回で2%を超えてキャンバスが違うか、倍率が違い、リフレッシュレートが1 Hzを
  超えて違う回が混ざるときは`conditions vary inside the window`と注記する。基準と比べるとき、
  キャンバスの幅か高さが基準の値から2%を超えて違うか、倍率が違い、リフレッシュレートが1 Hzを
  超えて違えば、その行を`check`にして差（`vs baseline`）を出さない。LinuxとmacOSの計測の
  手順は窓の大きさを指定する手段を持たないため、条件を記録して比べる。
- `--baseline-out`は、集計のあとに許可リストのキーだけの基準のJSONを書く（`docs/perf/baselines/`）。
  キーは`format`、`label`、`date`、`commit`、`scenario`、`settings`（`runs`、`warmup_runs`、
  `max_runs`）と、`hosts`の各機器の`kind`、`system`、`capture_offset_ms`、
  各対象の`reference`、`metrics`（中央値、P95、ばらつき、回数）、`states`、窓の回の中央値
  （`run_medians`）、`conditions`、`settle`である。回の名前、経路、sshの名前、環境変数、
  kritarc、取り込みの道具の場所は書かない。`--baseline`はこのファイルと、これまでの集計の
  JSON（`--summary`）のどちらも読む。基準の`settle.unsettled`に判定単位が並ぶと、比較の注記に
  `baseline unsettled`と出る。2026-11-16の基準では、`settle.unsettled`に5%未満に収束しなかった
  判定単位が入っている。それ以降の基準では、変更前との区間が0をまたいだ判定単位が入る。

```sh
scripts/perf/run.py --scenario scripts/perf/scenarios/pen-light.json \
  --hosts build/perf/hosts.json --label <名前> \
  --baseline-out docs/perf/baselines/<名前>.json
```

- `hosts.json`の対象に`"reference": true`を書くと、その機器の参照アプリになる。表の
  `minus reference`の列は、各対象の中央値から同じ機器の参照アプリの中央値を引いた値
  （ms、符号つき）である。基準に両方の値があれば、基準での差を`(base +2.8)`の形で添える。
  判定はこれまでどおり対象の値と基準の差で行う。参照アプリが機器に1つなら、参照アプリでない
  全対象がそれと比べられる。参照アプリが2つ以上ある機器（Linuxの X11 と Wayland など）では、
  参照アプリでない対象に`"against": "<参照アプリの対象名>"`を書き、書かない対象の列は空にする。
  参照アプリの行には列の値がない。
- 対象の起動コマンドが指すNixのストアパスは、GCの根（`nix-build -o`や`nix build --out-link`
  の出力リンク）の下のパスを使う。根のないストアパスは次のGCで消え、対象は
  `application exited before the measurement`で止まる。X11の参照アプリのPythonは
  `scripts/perf/pen-latency/reference-env.nix`で作る
  （`nix-build scripts/perf/pen-latency/reference-env.nix -o <出力リンク>`、起動コマンドは
  `<出力リンク>/bin/python3`）。
- macOSの計測では、`run-macos.sh`を実行する端末アプリに画面収録とアクセシビリティの許可を
  与える。`macos_capture`は入力を送る前にアクセシビリティの許可を調べ、ないときは
  `Accessibility is not granted to the process that runs this tool; posted mouse events would be dropped`
  を出して終了コード1で止まる。画面収録の許可がないときは
  `no shareable content (Screen Recording permission?)`で止まる。取り込むのは対象プロセスの、
  画面上にある100画素以上の窓のうち最も面積の大きい1つだけで、画面全体を取り込む経路はない。
  キャンバスが300画素未満のときは`no white canvas of at least 300 px visible`で止まる。入力の
  前に、キャンバスの中心が対象の窓のものであることを確かめ、前面になければ
  `the window of process ... is not in front at the canvas; no input was posted (...)`を出して
  終了コード1で止まる。計測中も100サンプルごとに前面を確かめ、対象が前面から外れたら入力を
  止めて`the window of process ... lost the front; input stopped (...)`で終了コード1で終わる。
  `run-macos.sh`は取り込みの終了コードが0でない回を`run N: capture failed: ...`として記録し、
  その場で終了コード1で止まる。計測の前にアプリを前面に出し、ポインターは対象の窓のタイトル
  バーに置く。
- OSをまたぐ比較は、絶対値よりも同じ回の参照アプリとの差で行う。
- 合成入力はOSの入力の入口から始まるため、ペンのハードウェアからOSまでの遅れは含まない。
  この区間は、`PenProbe.cs`で報告レートを数値として記録する。
- Windowsのホバーは、起動ごとに約56msと約63msの2つの状態に分かれる（L1（Windowsの約50msの
  遅れの原因の特定））。`capture_analyze.py`が各回を`hover.frame_to_arrival`の中央値と
  `rate.qt_tablet_move_interval`のp05で`low`/`high`/`unknown`に分け、`run.py`では基準の
  集計とのホバーの比較を状態ごとに行う。インクは全回でまとめる。状態の境目は2026-11-09の20回の値
  （低い状態 11.2msと3.0〜3.3ms、高い状態 9.6〜9.8msと0.5〜2.0ms）で決めた。状態の分類と
  状態ごとの比較はWindowsの対象だけで行う。LinuxとmacOSの対象は状態で分けず、ホバーも
  全回でまとめる。
- Windowsの対象は`presentmon`を`"off"`にするとPresentMonなしで測れる（既定は`on`）。
  PresentMonの記録がない回は集計に`PresentMon=none`と出し、内訳の比較から外す。CSVはあるが
  `TimeInQPC`の範囲が合成入力の期間の95%未満しか覆っていない回は`PresentMon=partial`と出し、
  同じく内訳の比較から外す（`run.py`の表には`present`/`partial`/`none`の回数を出す）。
- 速さの比較には`pen-light-speed-0p5.json`、`pen-light-speed-1p5.json`、
  `pen-light-speed-3p0.json`を使う。軌跡と設定は`pen-light.json`と同じで、`speed`だけが違う。
  `pen-light-speed-varied.json`は1本の線の中で速さを変える（前半を遅くして後半を一気に速くする線と、
  速いまま急に止める線を交互に置く）。`trajectory.py`の`speed_profiles`が、線の距離の割合
  （`until`）ごとに速さと`label`を指定する。`capture_analyze.py`は`label`を`move`で始まる
  フェーズとして1本の線にまとめ、位置から入力の時刻を求める。
- `capture_analyze.py`はインクのフレームを、その位置を通ったときのポインターの速さ
  （px/ms）で`ink.speed_groups`に分ける。各群に入力から表示までの時間と、ペン先と線の端の
  距離（`ink.pen_tip_to_edge_px`。取り込みの画素で、速さ×遅れ）を出す。速さが2倍以上または
  半分以下に変わり、それが続く箇所を`ink.speed_change`とし、変わった直後の80msの最大の遅れ、
  その後の安定した遅れ、安定した値に戻るまでの時間（`settle_ms`、3サンプル連続で
  安定値+max(3ms, 10%)以下）を出す。`run.py`は回をまたいで速さごとの中央値とばらつきを
  「ink speed groups」に出す。80msと250msの窓は、半本を3.0で描く時間（約167ms）に収まる
  解析上の値である。
- `capture_analyze.py`と`analyze.py`は、ペン先と表示された線の端の距離を`l2p`の指標として出す。
  フレームの時刻のペン先の位置は`inject.csv`の注入の位置と時刻から補間し、線の端は
  `capture.csv`の`dense_xmax`から校正のオフセットを引いて求める。`l2p.signed_gap_px`は
  正が線の端がペン先より後ろ（遅れが残る）、負が前（予測の行き過ぎ）を表す。
  `l2p.signed_gap_ms`はフレームの時刻を挟む注入の2点から求めた速さで割り、0.2px/ms未満の
  フレームはpxだけを出す。`l2p.residual_px`と`l2p.overshoot_px`は符号を分けた距離である。
  `l2p.speed_groups`はフレームの時刻の速さごとの中央値とP95、`l2p.speed_change`は速さが
  変わった直後の80msの窓の距離を出す。
- 注入の2点の間隔が、その線の通常の間隔の半分未満に縮むことがある（送信が遅れた後に
  取り戻すとき）。位置は1サンプル分進むため、その対だけの速さは軌跡の何倍にもなる
  （0.9px/msの回で18.14px/ms、2026-11-11 08:47）。`capture_analyze.py`は、間隔が縮んだ対の
  速さを、通常の間隔に最も近い近くの対から取る。通過の時刻は実際の対から求める。
- ストロークの待ち行列の遅れは、`stroke_paint`（点を待ち行列に入れた時刻）と`stroke_dab`
  （ストロークの処理がペイントデバイスに dab を描いた時刻）の組で測る。`analyze.py`は
  先入れ先出しで組にし、`contact.stroke_paint_to_dab`と、待ち行列に入れた時点の
  ポインターの速さごとの`contact.stroke_paint_to_dab_speed`を出す。`stroke_queue`に
  記録と組の数を出す。`stroke_dab`は`libs/painting/strokes/freehand_stroke.cpp`が
  `maskedPainter`の描画の後に記録する。

Wintabの対応範囲の差し替えは、正式版Qtがパケットを常に仮想デスクトップ全体に当てはめる
ため、`KisWintabPacketPeeker`が`WTPacketsPeek`で読んだ位置を`lcSysOrg`/`lcSysExt`（設定が
仮想画面全体なら仮想デスクトップ、任意の矩形ならその矩形）で計算し直し、
`KisInputManager`が同じ時刻の`QTabletEvent`の位置だけを差し替える。Wintabの時刻は
1msの分解能なので、同じ時刻のパケットは届いた順に1つずつ使う。近接の最初の押下では、
計算した位置と`QCursor::pos()`の差を`KisWintabTrust`が求め、2pxを超えるときはその近接の
間は差し替えない。Qtを更新したときは、実物のペンで
次を確かめる。

1. `LIBREPAINT_LATENCY_LOG`を出力先に設定し、タブレットの設定でWintabを選んで起動する
   （`librepaintdisplayrc`の`useWin8PointerInput=false`）。Windows Inkのままでは`WT_PACKET`が
   届かず、差し替えの経路を通らない。
2. `probe.csv`に`wintab_peek`（x=補正の有無、y=読んだパケット数）が出ることを確かめる。
3. ペンを近づけて動かし、`probe.csv`に`wintab_fix`（x=差し替えた、y=一致するパケットが
   なかった）が出ることを確かめる。出ないときはQtのパケットの並び（`lcPktData`）か
   イベントの時刻が変わっている。
4. 押下のたびに`wintab_trust`（x=1が信頼する、0が信頼しない、y=差の画素×10）が出ることを
   確かめる。0の近接では位置がQtのままになる。
5. 対応範囲を「任意の矩形」にして画面の左半分を指定し、タブレットの全面を使って線を引いた
   ときに、線が画面の左半分に収まることを確かめる。線が画面の全面に広がるときは、差し替えが
   効いていない。
6. 確かめた後に、起動の設定と`librepaintdisplayrc`を元に戻す。

### ストロークの記録

予測の線の評価は、利用者が実際に描いた1本のストロークを使う。アプリは環境変数
`LIBREPAINT_STROKE_RECORD`が指すファイルへ、入力イベントの時刻、位置、筆圧、傾き、
回転、接線圧力、ボタン、ポインタの種別、デバイスの種別を書く。変数を設定しない起動では
記録しない。

出力はJSONで、`format`が`librepaint-stroke-record`、`version`が1である。`source`は
記録したOS、ビルドのgitハッシュ、画面の幅と高さ、表示の倍率、キャンバスの倍率、ブラシの
大きさを持つ。`columns`は列の名前を並べ、`rows`は1サンプルを1行に書く。小数は有効数字
8桁で書く。アプリは離した2秒後と終了時に同じディレクトリーの一時ファイルへ書いてから
置き換える。サンプルが0件でもヘッダーだけのファイルを書く。

`scripts/perf/strokes/stroke_record.py summary FILE`は、`kind`ごとのサンプルの数、
押している区間の長さ、`event_ms`と`mono_ns`の間隔の中央値とP95と最大、移動の長さ、
外接の矩形、最大の速さ、筆圧の範囲、60度を超える向きの変化の数、50ms以上の停止の数を
表に出す。速さは論理ピクセルを秒で割った値である。形式が違うファイルは理由を出して
終了コード1で終わる。

参照の記録は`scripts/perf/strokes/`へ置き、以後の評価で再生に使う。

### 自動の確認（Q4の段ごとのE2E）

Q4（フォークをやめ、全プラットフォームで正式版の同じQtにする）の段ごとの確認は、Surfaceで
1つの入口から回す自動の確認で行う。`scripts/perf/check.py`が`run.py`と同じ`hosts.json`の
Windowsの対象を使い、`run-remote.sh`と`run-surface.ps1`で次の項目を順に実行する。判定は
Linux開発機で証拠のファイルから行い、`checks.json`に項目ごとの`pass`／`fail`と根拠の
パスを残す。

```sh
# Mac（計測機）。Windowsの対象はq4-e2e-stage3、q4-e2e-stage10、q4-e2e-fork。
./scripts/run-shared-test-env python3 scripts/perf/check.py \
  --scenario scripts/perf/scenarios/q4-e2e.json \
  --hosts build/perf/hosts.json --label q4-e2e --only windows
# 集め終わった結果を読み直す
python3 scripts/perf/check.py --scenario scripts/perf/scenarios/q4-e2e.json \
  --hosts build/perf/hosts.json --analyze-only build/perf/q4-e2e-<日時>
```

`windows_capture.exe`は`--monitor`を持つ版を使う（枠の変更中のフレームを`flicker.csv`へ
書く）。ビルドはファイル先頭の手順のとおりで、`--snapshot`と`--plan`の動作は変えない。
Surfaceへは`run-remote.sh`が`run-surface.ps1`、`Q4Check.cs`、`PenInject.cs`、
`windows_capture.exe`を写す。

| 項目 | すること | 合格の条件 | 根拠 |
| --- | --- | --- | --- |
| クリップボード | 透明を含む96×64の画像を開き、Ctrl+A、Ctrl+Cの後に`EnumClipboardFormats`で形式を数える | `PNG`（`image/png`を含む）があり、`CF_DIB`、`CF_DIBV5`、`CF_BITMAP`がない。クリップボードのPNGを復号した画素が元と8bitで1階調以内（透明の画素はアルファも1階調以内） | `clipboard-formats.txt`、`clipboard-png.png`、`clipboard-source.png` |
| タブの題名 | 名前の違う画像を2つ開き、Ctrl+Tabで往復する | 最初と戻した後の`GetWindowText`に文書Aの名前、切り替えた後に文書Bの名前があり、前後で題名が変わる | `tabs.txt` |
| 日本語配列 | `LoadKeyboardLayout("00000411")`を読み、窓へ`WM_INPUTLANGCHANGEREQUEST`を送り、`SendInput`でCtrl+Tabを送る | 配列を読み込め、題名が切り替わり、キーを離した後の`GetKeyState`でCtrl、Alt、Shift、Winが押下のまま残らない | `keyboard.txt` |
| ちらつき | `windows_capture --monitor`の間に対象の窓を数回`SetWindowPos`で変え、設定のダイアログを開いて閉じる | 真っ白なフレームと、大きさが変わったのに画面が更新されていないフレームの数が、同じ実行のフォーク版より`allowance`（真っ白2、更新なし2）を超えて多くない | `flicker.csv`、`flicker-log.txt`、`dialog.txt` |
| ペン（段2・段3） | 合成ペンで、キャンバスの出入り、縁をまたぐ線、1本の線、長押し、点、タイトルバーと枠からの戻り、起動直後の線を行う | 出入りで輪郭が出て消える。縁をまたぐ線が1回のストロークで右端まで写る。1本の線が1本に写る。長押しで`#32768`などのメニューの窓が出ず、押下が線になる。点が1つ。戻りでカーソルと輪郭が戻る。起動直後の線が描かれる | `pen/`の`probe.csv`、`pen-events.txt`、`actions.txt`、`*.bmp`、`popups.txt`、`cursors.txt`、`first/` |

`flicker.csv`の列は、フレームの時刻、窓のクライアント矩形、矩形が前のフレームから変わったか、
最初のキャンバス矩形の中の白い画素の割合、暗い画素の数、クライアント矩形の中で前のフレームから
変わった画素の割合、古い矩形のうち新しい矩形の外側で変わらなかった画素の割合である。真っ白は
`canvas_white_ratio`が0.98以上で暗い画素が20以下、更新なしは矩形が変わったフレームで
`changed_ratio`が0.002以下とする。数値はフォーク版との相対で決め、絶対の上限は置かない。

合成入力で再現できない項目（実物のペンの近接、指のタッチ、2本指のズームとパン）は
`checks.json`の`not_reproducible`に残し、Q4の最後に実機で確かめる。`run-surface.ps1`の
確認の分岐は`request.json`の`check`があるときだけ通り、通常の計測の動作を変えない。
`Q4Check.cs`は証拠を集めるだけで判定をせず、`check.py`がWindowsなしで判定を試験できる。

### 表示の経路ごとの画面の確認

Linuxでは、Waylandのセッションで既定の描画の経路がWaylandへの直接の接続になり、
それ以外のセッションではxcbになる。`krita/main.cc`では、`QT_QPA_PLATFORM`が未設定のときに
`libs/global/KisQpaPlatformChoice.h`の規則で値が決まる。利用者が`QT_QPA_PLATFORM`を
指定した場合は、その値が優先される。

経路ごとに、ペンの筆圧と傾きが届くか、ポップアップ、切り離したパネル、2つ目の窓が
表示されるかを、ログイン中のGNOMEのセッションがあるLinuxの開発機で確かめる。ペンの検査では、
アプリの起動の前に`virtual_tablet.py`で`/dev/uinput`に仮想のペンタブレットが作られ、
プラグインがペンの状態に進むと、筆圧を0.1から1.0へ、
横の傾きを−30度から+30度へ変えながら1本の線が描かれる。開発機では、NixOSの設定の
`hardware.uinput.enable`と`uinput`のグループで、利用者に`/dev/uinput`への書き込みを許している。`run-ui-check.sh`では、検査用の
プラグイン`scripts/perf/ui-check/waylandcheck`を入れたアプリが起動される。プラグインが
状態を1つずつ作り、各状態でmutterの画面共有を通して画面が撮られる。最初の状態の後に、
状態表示の欄を1回クリックする。Waylandでは、直前に実際の入力がないとポップアップが
開かないためである。

```sh
# Linuxの開発機
scripts/perf/ui-check/run-ui-check.sh ~/pen-latency/ui-check-wayland -- \
  env QT_QPA_PLATFORM=wayland LIBREPAINT_L1_MAXIMIZE_WINDOW=1 ~/pen-latency/dev-run.sh --nosplash
python3 scripts/perf/ui-check/check_ui.py ~/pen-latency/ui-check-wayland/states.jsonl --platform wayland
```

`check_ui.py`では、アプリが受け取ったペンの事象の筆圧と傾きの範囲、Qtの座標でポップアップがボタンの直下に出たか、パネルが切り離されて
表示されたか、2つの窓が表示されたかが判定される。Waylandではコンポジタが窓の位置を
決めるため、出力先の`<状態>.png`で画面上の配置を確かめる。

ペンの事象は、届いたウィジェットのクラス名ごとに数える。`check_ui.py`は`KisOpenGLCanvas2`、`KisOpenGLChildWindowCanvas`、`KisQPainterCanvas`のいずれかが
受け取った事象が1つ以上あることを確かめ、ストロークがキャンバスの入力の経路を
通ったことを判定する。子ウィンドウのキャンバスに切り替えても、同じ判定で入力の
経路を検査できる。

ポップアップパレットと選択の操作パネルでは、キャンバスの上に重ねて描かれたことを
画面の画素で確かめる。パレットの状態では、既定の入力の割り当てで右ボタンに
割り当てられたポップアップウィジェットの表示を開くために、キャンバスへ右ボタンの
押下と解放を送る。選択の操作パネルの状態では、パレットを閉じ、選択の操作パネルを
有効にする設定を切り替え、文書の中央の半分を矩形で選択する。パレットでは状態が可視で、
記録した矩形の中心の画素が、その隣で取ったキャンバスの背景の画素と違うことを
`check_ui.py`が確かめる。選択の操作パネルでは、状態が可視で、`select-all`のボタンの画素が
キャンバスの背景と違うことを確かめる。重ねた物の位置は、記録した矩形の近くを縦に探し、
背景と違う画素が続く最も長い区間の中央として取る。

GNOME 50ではXorgのセッションが廃止されたため、xcbの経路を実際のXサーバーで確かめる検査は、
`UI_CHECK_SESSION=xorg`を指定してDockerのコンテナの中のXorgで行う。`xorg-server.sh`を実行すると
空のイメージとホストのNixのストアを読み取り専用で使うコンテナで仮想の画面のドライバーを使う
1920×1080のXorgが起動される。コンテナには仮想のペンタブレットの装置だけが渡され、Xorgの
libinputのドライバーでペンとして読まれる。ホストのキーボードとマウスはホストのセッションに残る。
アプリのOpenGLを使う窓はGLXがないと一部が黒く表示されるため、コンテナにはnixpkgsのMesaが
`/run/opengl-driver`として渡され、XサーバーでソフトウェアのGLXが使えるようになっている。
窓の管理にはopenboxを使い、画面は`xwd`で撮る。道具は`xorg-env.nix`で用意し、開発機の利用者は
`docker`のグループに入っている必要がある。ホストに残るのは`build/perf/xorg-env`が指すNixのストアのパスと、
空のイメージ`librepaint-empty:1`である。

```sh
# Linuxの開発機
nix-build scripts/perf/ui-check/xorg-env.nix -o build/perf/xorg-env
UI_CHECK_SESSION=xorg scripts/perf/ui-check/run-ui-check.sh ~/pen-latency/ui-check-xorg -- \
  ~/pen-latency/dev-run.sh --nosplash
python3 scripts/perf/ui-check/check_ui.py ~/pen-latency/ui-check-xorg/states.jsonl --platform xcb
```

KDE Plasmaでの検査は、`UI_CHECK_SESSION=kwin`を指定してDockerのコンテナの中のKWinで行う。
`kwin-server.sh`を実行するとKWinが1920×1080の仮想の出力で起動され、アプリはその
Waylandの接続口に表示される。KWinはホストのGPUの描画専用の装置だけを使って描き、画面の出力は
GNOMEが使ったまま残る。画面はKWinの`org.kde.KWin.ScreenShot2`で撮る。仮想の出力のKWinでは入力の装置が
読まれず、入力はKWinの擬似入力のプロトコル`org_kde_kwin_fake_input`だけで受け付けられる。
そのため、ポップアップに必要な実際の入力は`kwin_click.py`のクリックで与え、ペンの検査は
`--no-pen`で外す。ペンの筆圧と傾きは、GNOMEとXorgの検査で確かめる。クリックが状態表示の欄に
当たるようにアプリの窓を最大化して起動する。道具は`kwin-env.nix`で用意する。

```sh
# Linuxの開発機
nix-build scripts/perf/ui-check/kwin-env.nix -o build/perf/kwin-env
UI_CHECK_SESSION=kwin scripts/perf/ui-check/run-ui-check.sh ~/pen-latency/ui-check-kwin -- \
  env LIBREPAINT_L1_MAXIMIZE_WINDOW=1 ~/pen-latency/dev-run.sh --nosplash
python3 scripts/perf/ui-check/check_ui.py ~/pen-latency/ui-check-kwin/states.jsonl --platform wayland --no-pen
```

### wgpuの組み込みの試験アプリ

段階Gでキャンバスの表示をwgpuへ移す前に`scripts/perf/wgpu-embed`の試験アプリで3つの項目を確かめる。
1つ目はネイティブの子ウィンドウにペンタブレットの入力が届くか、2つ目はツールの装飾と
キャンバスに重ねたウィジェットが見えるか、3つ目は同じ点を描いたときの遅れがQOpenGLWidgetより
短いかである。

試験アプリには2つのキャンバスがあり、`--canvas gl`ではQOpenGLWidget、`--canvas wgpu`では
ネイティブの子ウィンドウへwgpuが直接描く。どちらのキャンバスでも、製品と同じくCPUの画像に
インクを描き、ホバーの印と装飾を別の画像にQPainterで描き、変わった矩形だけをGPUの
テクスチャへ送って1回の描画で重ねる。印は参照アプリと同じで、取り込みの計測でそのまま測れる。
装飾は橙色の円で、取り込みではインクとして数えられない明るさにしている。製品と条件をそろえるため、
OpenGLのキャンバスでは交換で垂直同期を待たず、wgpuは画面をつないでいるGPUを選ぶ。
wgpuの表示方式は`--present`で`fifo`、`mailbox`、`immediate`から選ぶ。製品と同じく交換で待たない
方式は`mailbox`である。

道具は`env.nix`で固定版のnixpkgsのQt 6.12.0とwgpu-native 29.0.1.1をバイナリキャッシュから得る。
`build.sh`では`build/perf/wgpu-embed`に構築し、Qtのプラグインの場所とVulkanの読み込み部の場所を
設定する起動スクリプト`wgpu-embed-check`が書き出される。

```sh
# Linuxの開発機
scripts/perf/wgpu-embed/build.sh
scripts/perf/wgpu-embed/check.sh wgpu wayland ~/pen-latency/wgpu-embed/check-wgpu-wayland mailbox
```

macOSでも同じ`build.sh`で構築できる。wgpuはMetalで描き、キャンバスのNSViewにCAMetalLayerを付けて描画面にする。
Metalではmailboxを使えないため、交換で待たない方式は`immediate`である。macOSには仮想のペンタブレットの
仕組みがないため、写しは`--demo`で起動時に線とホバーの印を描かせ、`macos_capture`の`--snapshot`で撮る。

```sh
# Mac
scripts/perf/wgpu-embed/build.sh
build/perf/wgpu-embed/wgpu-embed-check --canvas wgpu --present immediate --demo --overlay-widgets &
<macos_capture> --window-pid $! --out <出力先> --snapshot
```

Windows向けにはLinuxの開発機で`build-windows.sh`を実行して交差構築する。製品のWindows向けの構築環境の
MinGWとQtを使い、wgpu-nativeは`wgpu-native-windows.nix`で固定版のnixpkgsから交差構築する。
バイナリキャッシュにこの構築はないため、初回は約15分かかる。`build/perf/wgpu-embed-windows/deploy`に
実行ファイル、Qtのプラットフォームのプラグイン、読み込まれるDLLが集められる。このフォルダーを
Windowsの機器へ写し、`run.py`のWindowsの対象では`runner_target`を`LibrePaint`、`app`を実行ファイルにする。
Windowsの計測の道具からは引数を渡せないため、キャンバスと表示方式は`env`の`WGPU_EMBED_CANVAS`と
`WGPU_EMBED_PRESENT`で選ぶ。

```sh
# Linuxの開発機
scripts/perf/wgpu-embed/build-windows.sh
```

`check.sh`では、アプリの起動の前に`virtual_tablet.py`で仮想のペンタブレットが作られ、
1本の線が描かれる。続いてキャンバスがクリックされ、ポインターをキャンバスに置いたまま画面が撮られる。
`summary.txt`には、キャンバスが受け取ったペンの事象の件数と筆圧の範囲が書かれる。
`hover/first-frame.png`では、インク、ホバーの印、装飾の円、`--overlay-widgets`の2つの
ウィジェットの見え方を確かめる。遅れは`scripts/perf/run.py`の対象に起動スクリプトを書いて測る。
`before`にOpenGLのキャンバスの対象を書くと交互に測った差の95%信頼区間で判定される。
Waylandでは、キャンバスの面にWaylandの表示時刻の通知を付け、各フレームを渡した時刻と表示された時刻を
`reference.log`に書く。`scripts/perf/pen-latency/presentation_check.py`に計測の回のフォルダーを渡すと
入力から画像を渡すまで、画像を渡してから表示されるまで、表示から取り込みまでに分けて集計される。

```json
{"name": "embed-gl-wayland", "capture_dense": 12,
 "command": ["env", "QT_QPA_PLATFORM=wayland", "<repo>/build/perf/wgpu-embed/wgpu-embed-check", "--canvas", "gl"]},
{"name": "embed-wgpu-wayland-mailbox", "capture_dense": 12, "before": "embed-gl-wayland",
 "command": ["env", "QT_QPA_PLATFORM=wayland", "<repo>/build/perf/wgpu-embed/wgpu-embed-check",
             "--canvas", "wgpu", "--present", "mailbox"]}
```

GNOMEのWaylandでQtが窓の枠を自分で描く場合は、ネイティブの子ウィンドウに次の制約がある。
キャンバスに重ねたネイティブでないウィジェットは、キャンバスの面の下に隠れる。ネイティブの
ウィジェットは、中身がタイトルバーの高さだけ下にずれて表示される。Qt 6.12.0の
`QWaylandShmBackingStore::flush`では、ネイティブの子ウィンドウへ写すときに窓の枠の余白が
足されないためである。Qtの既定では、ネイティブにしたウィジェットの兄弟と先祖の兄弟もネイティブに
なるため、試験アプリでは`Qt::AA_DontCreateNativeWidgetSiblings`を設定している。
`--native-siblings`を付けるとQtの既定の振る舞いを再現できる。xcbと、窓の枠を消した
Waylandでは、すべてのウィジェットが正しい位置に表示される。
### ホールド図形の検証

形状認識、編集中の表示、文書への確定をそれぞれの所有者で検査する。

```sh
run-test KisQuickShapeContractTest
run-test KisFingerHoldDetectorContractTest
run-test KisQuickShapePreviewContractTest
run-test FreehandStrokeContractTest
run-test kis_display_color_transform_test
```

実機では自由描画の直線、楕円、円を500ms保持して図形編集へ移り、ペンを接触させたまま
直線の短縮・延長と始点を越える終点移動、楕円と円の拡大縮小を繰り返す。
楕円は中心からの距離を保った移動で回転し、距離と角度を同時に変えて拡大縮小と回転を確認する。
ホールド開始位置へ戻すと認識時の大きさと向きに戻ることを確認する。
弱い筆圧と強い筆圧でそれぞれ図形編集へ移り、ホールド直前の太さが表示と確定後の描画へ
反映されることを確認する。編集中の筆圧変更と解放時の筆圧低下でも太さを維持する。
筆圧で薄くなるブラシ、質感やランダムな変化を持つブラシで図形編集へ移り、線の透明感・色・
質感がブラシ見本に反映され、変形中に維持されることを確認する。
解放後は元のブラシが文書の解像度で描画することを確認する。
変形中はブラシ見本で形状を表示し、消しゴム、合成方法、選択範囲、ミラー描画は
解放後の文書へ設定どおりに適用されることを確認する。
編集中の設定変更後も保存した設定を維持する。
直線の始点が固定され、終点がペン位置に一致することを確認する。
編集中の図形が連続して表示され、旧位置が消えることを確認する。
縮小表示とキャンバス回転で線の輪郭が滑らかに表示されることを確認する。
3508×2480の文書を全体表示し、大きな楕円の拡大縮小・回転でも入力が連続して届き、
編集中の表示が追従することを確認する。拡大表示でも可視範囲内の線と背景を比較する。
短い間隔で取消し・新規描画・ツール切替えを繰り返し、以前の描画結果が再表示されないことを確認する。
追加の指を触れている間だけ円になり、指を離すと楕円に戻ることを確認する。デスクトップではShiftキーで同じ確認をする。
円のままペンを離して確定し、
解放後のブラシ描画をUndo一回で取り消し、Redoで復元する。
Androidでは、ペンを離した直後に次の線を描き始め、線の始点が欠けずに描かれることを確認する。
図形の編集中に画面へ置いた手のひらで、整った形への切替えが起きないことを確認する。
ツール切替えで図形編集を取り消した場合は、元の文書画像が残ることを確認する。
拡大縮小とキャンバス回転、前景色、不透明度、消しゴム、選択範囲と合成方法を変えて反復する。

## デスクトップ

### 更新の確認

デスクトップ版のようこそ画面には「Check for new releases」の切り替えがある。
既定は無効で、有効にするまで通信は発生しない。設定は`kritarc`の
`CheckForUpdates`に保存される。有効にすると、起動のたびにGitHub Releasesの
最新のリリースが照会され、タグの版番号が`LIBREPAINT_VERSION_STRING`より新しい
場合に、ようこそ画面へリリースのページへのリンクが表示される。照会の失敗と
最新である場合は、画面に何も表示されない。結果は利用記録のログに1行で残る。

実装は`libs/application/ui/update/`にあり、CMakeの設定`ENABLE_UPDATERS`で
構築に含める。既定はデスクトップで有効、AndroidとiPadOSで無効である。
`KisManualUpdater`では照会と通知だけを行う。AppImageから起動した場合は、
同梱の更新ツールがあれば`KisAppimageUpdater`が使われ、ようこそ画面から
AppImageを更新できる。

```sh
run-test KisManualUpdaterContractTest
```

### macOS

Apple Silicon上で次を実行する。ツールチェーンと機能の定義は
[nix/macos/krita.nix](../../nix/macos/krita.nix)と`flake.lock`が所有する。

```sh
nix build .#librepaint-macos
open result/bin/LibrePaint.app
```

出力は実行時ライブラリーをNixの依存集合に保持する開発用バンドル。
配布用バンドルは、Nix出力から実行時部品をスタンドアロン配置し、選択した方式で
署名した後にDMGへ収録する。`--output-dir`は処理開始時に再作成されるため、専用の
作業ディレクトリーを指定する。

```sh
install_dir="$(nix build .#librepaint-macos --no-link --print-out-paths)"
python3 packaging/macos/macos-deploy.py \
  --install-dir "$install_dir" \
  --output-dir <専用作業ディレクトリー>/standalone \
  --source "$PWD"
python3 scripts/platform/audit-macos-bundle.py \
  <専用作業ディレクトリー>/standalone/LibrePaint.app
```

`macos-deploy.py`は既定でアドホック署名を使う。Developer IDなど別の署名方式を
使用する場合は`--signing-identity <識別名>`または`MACOS_CODESIGN_IDENTITY`で指定する。
実行時閉包の監査は署名前と署名後に自動実行され、署名の検証は署名後の成果物監査が
担当する。全Mach-Oのarm64種別、アプリ内の
依存解決、RPATH、インストール名の衝突、iconvのApple／GNU ABI、シンボリックリンク、
開発・試験用部品の不在、Krita画像プラグイン、Python／PyQt、FFmpeg／MLT、frei0r、G'MIC、
sdl2-compatが動的に読み込むSDL3、フォント、アイコン、翻訳、および最終署名を検査する。
依存収集は元のMach-Oが参照する絶対パスからライブラリーをコピーし、同じ走査で
参照先をバンドル内の相対パスへ変更する。別名リンクを実体へ解決し、追加した部品も
同じ解析待ち集合へ登録する。解析済み数と残件数を表示する。
同名で内容が異なる依存ライブラリーは別の内部ディレクトリーへ保持し、各利用側を
元の部品へ結び付ける。Python利用側は同じ版の内蔵Frameworkを共有する。
Apple iconvの参照はmacOS標準ライブラリーへ戻し、GNU iconvは同梱する。
解決不能な依存や配置済み部品との不一致は対象パスを示して終了する。

空のDMG作業ディレクトリーから次を実行する。生成物は同ディレクトリーの
`_packaging`に保存される。

```sh
python3 <リポジトリー>/packaging/macos/macos-apptodmg.py \
  <専用作業ディレクトリー>/standalone/LibrePaint.app \
  --media-path <リポジトリー>/packaging/macos \
  --dmg_name LibrePaint-<版番号>-aarch64-macos
<リポジトリー>/scripts/platform/check-macos-release-dmg \
  _packaging/LibrePaint-<版番号>-aarch64-macos.dmg
```

`check-macos-release-dmg`はUDIFを検証して読取り専用でマウントし、DMG内の単一Appへ
同じ成果物監査を適用してからデバイスを取り外す。
個別の依存環境を初回に開く入口は`nix develop .#librepaint-macos`。
自動検査後、マウントしたアプリで起動・終了、主要画像形式の読込・保存、Python
プラグインと映像機能を確認する。

`.kra`、`.krz`、`.ora`、`.procreate`、`.clip`のFinderのサムネイルとQuick Lookのプレビュー、
`.kra`、`.krz`、`.ora`のSpotlightの取り込みは、`krita/integration/`の3つの部品で
提供する。サムネイルとプレビューは
アプリ拡張`Contents/PlugIns/LibrePaintThumbnail.appex`と
`Contents/PlugIns/LibrePaintPreview.appex`で、文書の中の保存済みのプレビュー画像を
返す。選び方は`krita/thumbnailer/`と同じで、256画素までは`preview.png`と
`Thumbnails/thumbnail.png`を、それより大きい要求とプレビューでは`mergedimage.png`を
先に読む。`.procreate`ではProcreateが保存した`QuickLook/Thumbnail.png`を読み、この画像を
持たない文書にはサムネイルを返さない。`.procreate`の型には、Procreateが自分の型として
宣言している識別子`si.savage.procreate.document`を`UTImportedTypeDeclarations`で借りる。
`CFBundleDocumentTypes`には載せないため、既定のアプリの関連付けは変わらない。Spotlightの取り込みは
`Contents/Library/Spotlight/LibrePaintSpotlight.mdimporter`で、`maindoc.xml`、`documentinfo.xml`、`stack.xml`から大きさ、色空間、解像度、
レイヤー名、作者を返す。システムはサンドボックスの権限で署名されたアプリ拡張だけを
読み込むため、`install-macos-incremental`と`macos-deploy.py`では
`krita/integration/common/appex_sandbox.entitlements`を付けてアドホック署名する。
保存済みのプレビューの選び方、Spotlightの作成者の欄、型の宣言の契約テストと、展開した
アプリでの確認は次のとおりである。

```sh
ctest --test-dir build/tdd-macos -R 'LibrePaintStoredPreviewContractTest|LibrePaintSpotlightCreatorContractTest'
python3 scripts/tests/test_thumbnail_type_declarations.py
lsregister -f <展開先>/bin/LibrePaint.app
pluginkit -a <展開先>/bin/LibrePaint.app/Contents/PlugIns/LibrePaintThumbnail.appex
pluginkit -a <展開先>/bin/LibrePaint.app/Contents/PlugIns/LibrePaintPreview.appex
pluginkit -m -A -vv -i local.librepaint.macos.dev.thumbnail
qlmanage -p <文書>
mdimport -t -d1 -o <出力のplist> <文書>
```

`lsregister`は`/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/`
にある。サムネイルは`QLThumbnailGenerator`で要求すると拡張機能が使われる。
macOSのサムネイルのエージェントでは、型ごとに最初に選ばれた拡張が使い続けられる。
アプリの登録より前に`.kra`などのサムネイルが要求された環境では、その後に登録しても
システムの画像用の拡張が使われる。確認では、登録を済ませてから最初の要求を出す。
`qlmanage -t`は拡張機能を探さずに止まり、`qlmanage -p -o`と`mdimport -t -d2`は
システムの道具の側で例外を出して終了するため、確認には使わない。
Spotlightの試験では`.mdimporter`を`~/Library/Spotlight`へ複写し、`mdimport -r`で知らせる。
確認の後は`pluginkit -r`、`lsregister -u`、複写の削除で登録を戻す。

`.clip`の型の持ち主はCLIP STUDIO PAINTで、`jp.co.celsys.CLIPSTUDIOPAINT.clip`を書き出し、
サムネイルとプレビューの拡張も持つ。同じ型の拡張が2つになると、どちらが使われるかが定まらない。
このためLibrePaintは、別の識別子`io.github.serika12345.librepaint.clip-document`を
`UTImportedTypeDeclarations`だけで宣言し、拡張の対象にする。CLIP STUDIO PAINTがあるMacでは、
書き出された型が優先され、CLIP STUDIO PAINTの拡張が使われる。LibrePaintの拡張は、
表`CanvasPreview`のPNGをシステムの`libsqlite3`で読む。`common/libsqlite3.tbd`で、使う関数だけを宣言している。

### Linux

x86_64 Linux上で、依存物の準備、アプリ構築、起動を行う。

```sh
nix build .#linux-dependencies --no-link
nix build .#librepaint-linux
nix run .#librepaint-linux
```

アプリは`result/bin/LibrePaint`。個別の初回環境は`nix develop .#librepaint-linux`。
`.kra`、`.krz`、`.ora`、`.procreate`、`.clip`のサムネイルは、`krita/thumbnailer/`の実行
ファイル`librepaint-thumbnailer`で作る。文書の中に保存済みのプレビュー画像を取り出して
縮小するため、文書の描画は行わない。`.procreate`では、Procreateが保存した
`QuickLook/Thumbnail.png`を使う。`.clip`では、ファイルの中のSQLiteの表`CanvasPreview`にある
PNGを使う。`share/thumbnailers/librepaint.thumbnailer`
がサムネイルの登録で、この形式を読むファイルマネージャーで使われる。共有のMIMEの
定義では`.krz`は`application/x-krita`に含まれ、`.procreate`と`.clip`の型はない。
`share/mime/packages/librepaint-procreate.xml`で`application/x-procreate`と
拡張子の対応を宣言し、`librepaint-clip.xml`で、IANAに登録されている型`image/vnd.clip`と
拡張子、先頭の8バイト`CSFCHUNK`の対応を宣言する。デスクトップのエントリーには載せないため、既定のアプリは
変わらない。登録は導入先の`share`がデスクトップの検索の対象に入る導入方法で
有効になる。KDEのDolphinでは、KDEが提供するサムネイルの部品で`.kra`が表示される。

```sh
run-test LibrePaintThumbnailContractTest
librepaint-thumbnailer <入力の.kra、.krz、.ora、.procreate、.clip> <出力のPNG> <大きさ>
```

AppImageでは、`libs/ui/utils/KisAppimageThumbnails.cpp`が利用者の同意を得て、
`~/.local/share/thumbnailers/librepaint-appimage.thumbnailer`を書く。GNOMEのサムネイルの
作成は`/usr`だけが見える隔離環境で動き、ホームにあるAppImageを呼び出せない。そのため、
`krita/thumbnailer/appimage-thumbnailer.py`の内容を`Exec`の行に埋め込み、システムの
`/usr/bin/python3`で保存済みのプレビュー画像を取り出す。画像は縮小せずに渡す。
`Exec`の行はGNOMEとKDEで分割の規則が異なるため、スクリプトには二重引用符、逆斜線、
`$`、逆引用符、`%`を書かない。スクリプトか登録の形を変えたときは`entryRevision`を
増やす。番号が違う登録は、次の起動時に書き直される。

同意の確認は、文書を指定しない最初の起動で1回だけ表示する。後からの変更は、一般設定の
「その他」の項目か、次の引数で行う。

```sh
LibrePaint-<版番号>-x86_64.AppImage --add-thumbnails
LibrePaint-<版番号>-x86_64.AppImage --remove-thumbnails
run-test KisAppimageThumbnailsContractTest
```

次の形式は登録の対象から外す。

- ほかのサムネイルの登録がすでにある形式
- 関連付けられたアプリがある`.procreate`と`.clip`
- PythonにSQLiteの部品がない環境での`.clip`
- `update-mime-database`がなく、型の宣言もない環境での`.procreate`と`.clip`

登録はAppImageを削除した後も動き続ける。解除では、LibrePaintが書いた登録と型の宣言だけを
削除する。

配布用AppImageは完成済みアプリと依存物から作成する。

```sh
nix build .#librepaint-linux-appimage --out-link LibrePaint-x86_64.AppImage
```

AppImageには更新ツールの`appimageupdatetool`と、更新元を示す更新情報
`gh-releases-zsync|serika12345|librepaint|latest|LibrePaint-*-x86_64.AppImage.zsync`
が入る。AppImageから起動してようこそ画面の更新の確認を有効にすると、GitHub
Releasesの最新のリリースの`.zsync`と照合され、差分のダウンロードで新しい
AppImageが元のファイルの隣に作られる。リリースには`.zsync`を一緒に載せる。

```sh
nix build .#librepaint-linux-appimage-zsync --out-link LibrePaint-x86_64.AppImage.zsync
```

署名する場合は、GPGの鍵を指定して`scripts/platform/sign-appimage`を実行する。
署名と公開鍵がAppImageの中の`.sha256_sig`と`.sig_key`の区画へ書き込まれ、
署名後の内容に合わせて`.zsync`が作り直される。署名したAppImageからの更新では、
ダウンロードしたAppImageの署名が同じ鍵で検証される。必要なコマンドは`gpg`、
`objdump`、`zsyncmake`である。

```sh
scripts/platform/sign-appimage LibrePaint-<版番号>-x86_64.AppImage <GPGの鍵のID>
scripts/platform/sign-appimage --verify LibrePaint-<版番号>-x86_64.AppImage
```

AppImageの作成段階は`scripts/platform/audit-linux-appimage.py`を実行し、同梱した
x86_64 ELFのインタープリター、共有ライブラリーと実行時探索パス、Nixストア参照、
シンボリックリンクを検査する。Kritaのプラグイン、Python／PyQt、G'MIC、XCF、
FFmpeg／MLT、Qt XCB／Wayland、Breezeアイコンとフォント構成を実行時契約として確認し、
ヘッダー、静的ライブラリー、CMake／pkg-config／qmake／GObject／Valaの構築資料と
構築用実行ファイルを拒否する。
動的リンカーは絶対パスで指定した同梱ファイルとして解決し、各実行時探索パスの
有効性を確認する。同梱実行ファイルが選択するglibc動的リンカーの既定探索先を
共有ライブラリーの解決に使用する。
値全体が空のRPATH／RUNPATHタグは探索先を持たないものとして扱う。
コロンで区切った探索パス内の空要素は現在のディレクトリーを参照するため拒否する。
`/run/opengl-driver/lib`と`/run/opengl-driver-32/lib`だけを描画ドライバーの
明示したホスト境界として許可する。
`scripts/platform/check-release-assets`は公開前後に同じ検査を完成AppImageへ再実行する。

LinuxのOpenColorIOは`flake.nix`の依存定義でインストール先のRPATHを指定する。
`nix/linux/appimage.nix`はlibidn2とlibunistringの配布用コピーから、Nixの基礎依存構築で
消去した参照を除去する。圧縮と成果物監査は別の派生物とし、監査の変更時は圧縮済み出力を再利用する。
配布物のプラグイン集合は必要機能の収録で検査し、個数は監査結果として集計する。

Linuxの色管理構成はQt DBusの検出結果から決まる。Qt DBusを検出した構成は
`kritacolord`を組み込み、検出しない構成はダミー実装を組み込む。検出経路を変更した場合は、
標準構成と`-DHAVE_DBUS=ON`を指定した構成の双方で`KisColorManagerPublicApiTest`と
`KisColordPublicApiTest`を実行し、同じcolord実装を選択することを確認する。

実行にはLinuxユーザー名前空間が必要。配布前に対象システムとGPUでOpenGL表示を確認する。
NixOS以外ではnixGL形式のラッパーが必要になる場合がある。

既存の依存配置からローカルAppImageを作る場合は、Debian互換環境で次を実行する。
依存配置にはQt／KF、Python／PyQt、画像・媒体ライブラリー、翻訳、MIMEデータ、
`linuxdeployqt`、AppImage実行時ファイルを用意する。必要なコマンドは`bash`、`cmake`、
`dpkg`、`git`、`nproc`、`patchelf`、`realpath`、`rsync`とC／C++ツールチェーン。

```sh
LIBREPAINT_DEPS_PATH=/absolute/path/to/dependencies \
  packaging/linux/appimage/build-krita.sh /absolute/path/to/appimage-work "$PWD"
LIBREPAINT_DEPS_PATH=/absolute/path/to/dependencies \
  packaging/linux/appimage/build-image.sh /absolute/path/to/appimage-work "$PWD"
```

作業ディレクトリーに`LibrePaint-<version>-<revision>-<architecture>.AppImage`を生成する。
依存配置の旧変数`KRITA_DEPS_PATH`は`LIBREPAINT_DEPS_PATH`が未設定の場合だけ使う。

### Windows

x86_64 Linuxから`x86_64-w64-mingw32`向けに構築する。
日常の編集は`build-incremental windows build`で、専用ソース配置へ変更分を同期し、
実行時に読み込むプラグインまで作り直す。`krita`の対象だけを構築した場合は、
実行時に読み込むプラグインが構築されない。配布用の構築は次を使う。

```sh
nix build .#windows-dependencies --no-link
nix build .#librepaint-windows
nix build .#librepaint-windows-archive
nix build .#librepaint-windows-installer
```

アプリ出力は`result/bin/LibrePaint.exe`を含む可搬ディレクトリー。
アーカイブ出力は`result/LibrePaint-<version>-x86_64-windows.zip`。
ZIPの最上位には、展開したフォルダーから起動するショートカットが入る。
`LibrePaint.lnk`で通常の起動、`LibrePaint-animation.lnk`でアニメーション用の
作業領域、`LibrePaint-minimal.lnk`で最小構成の作業領域が開く。展開先に依存
しないよう、`scripts/platform/make-windows-shortcut.py`で`%COMSPEC%`を対象に
したショートカットを作り、ショートカットを開いたフォルダーの
`bin\LibrePaint.exe`を起動する。インストーラーでは、同じ2つの作業領域の
ショートカットがスタートメニューに作られる。
インストーラー出力は`result/LibrePaint-<version>-x86_64-windows-setup.exe`。
DLL、Qtプラグイン、QML、Python／PyQt、G'MIC、媒体処理、翻訳、フォント、`qt.conf`を同梱する。

インストーラーは、可搬ディレクトリーの内容を[NSISの定義](../../packaging/windows/installer/installer_krita.nsi)で
まとめたものである。構築ホストの`makensis`で作るので、Windowsの機器は要らない。
導入先の既定は`C:\Program Files\LibrePaint (x64)`で、スタートメニューとデスクトップの
ショートカット、アンインストーラー、`HKLM\Software\LibrePaint`の登録が作られる。
導入には管理者権限が要る。

エクスプローラーでの`.kra`、`.krz`、`.ora`のサムネイルとプロパティの表示は、
Kritaプロジェクトが配布している構築済みのシェル拡張のDLLが担う。Nixの定義がこのDLLを
SHA256で固定して取得し、インストーラーに同梱する。

`.procreate`と`.clip`のサムネイルは、`packaging/windows/thumbnails/`から作る64ビットの
DLLが形式ごとに1つずつ担う。Procreateが文書の中に保存した`QuickLook/Thumbnail.png`と、
CLIP STUDIO PAINTがファイルの中のSQLiteの表`CanvasPreview`に保存したPNGを、WICで縮小して
エクスプローラーへ渡す。zlib、SQLite、C++の実行時ライブラリーは静的にリンクし、DLLが
読み込むのはWindowsのシステムのDLLだけである。インストーラーは拡張子の
`shellex`のサムネイルの項目だけを書き込み、既定のプログラムは登録しない。
拡張子に既定のプログラムか、ほかのサムネイルの処理がすでにある機器では、その形式の
DLLも登録も書き込まない。アンインストーラーは、その項目が自分のDLLを指している場合に
限って削除する。
Nixの構築では、保存済みの画像の読み取り処理の試験を構築機で実行してからDLLを作る。

```sh
nix build .#librepaint-windows-procreate-thumbnail
nix build .#librepaint-windows-clip-thumbnail
```

インストーラーは、導入先の機器にあるほかの製品の登録を残す。

- `.kra`、`.krz`、`.ora`に既定のプログラムが登録されている場合は、その登録を残し、
  「プログラムから開く」の一覧にLibrePaintを加える。
- KritaまたはKritaのシェル拡張がサムネイルを提供している場合は、シェル拡張の部品を
  導入の対象から外す。`.procreate`と`.clip`のサムネイルは、この場合も形式ごとに判定して
  登録する。
- アンインストーラーは、このインストーラーが書き込んだ登録だけを削除する。

`makensis`に`-DLIBREPAINT_DEV`、`-DLIBREPAINT_APPNAME="LibrePaint Dev"`、
`-DLIBREPAINT_PROGID=LibrePaintDev`を渡すと、開発版のインストーラーになる。
開発版は別の導入先と登録名を使い、ファイルの種類とシェル拡張を登録しない。

増分構築では、依存は`windows-dependencies`の構築結果を再利用し、`krita.dll`と
`libkrita*.dll`、実行時に読み込むプラグインをまとめて作り直す。

```sh
nix build .#windows-dependencies --no-link
systemd-run --user --unit=librepaint-win-configure --collect --wait \
  --working-directory "$PWD" \
  bash -lc './scripts/build-incremental windows configure'
systemd-run --user --unit=librepaint-win-build --collect --wait \
  --working-directory "$PWD" \
  bash -lc 'CMAKE_BUILD_PARALLEL_LEVEL=5 ./scripts/build-incremental windows build'
./scripts/build-incremental windows path
```

構築の前に、ほかの構築や`verify`が動いていないことを確かめる。

```sh
systemctl --user list-units "q*" "librepaint-*" "l1-*" "l2-*" "win-*" --no-legend
```

構築は1本のsystemdのuser unitで動かし、終了を待ってから次を始める。

構成指紋はQtの定義、CMakeフラグ、ソース準備から作られ、ソース配置とNinja木は
`build/windows/x86_64/<構成指紋>/`に置く。コンパイラーキャッシュは
`.cache/librepaint/ccache/windows`を共有する。初回だけ`configure`が
ソース配置とCMake構成を作り、以後は`build`が変更された翻訳単位とDLLだけを更新する。
`nix/windows`を変えたときは新しい木が作られる。

端末へ構築物をコピーするときは、`./scripts/build-incremental windows build`を対象なしで実行する。
`krita`ターゲットは`krita.dll`と`libkrita*.dll`だけを更新するため、
`kritadefaultpaintops.dll`などのプラグインは古いまま残る。
続いて`python3 scripts/platform/check-windows-dll-imports.py`を実行し、
`bin`の`krita*.dll`、`libkrita*.dll`、`LibrePaint.exe`が同じディレクトリーのDLLから
取り込む名前をすべて輸出していることを確認する。検査が0件の欠落を報告してから端末へコピーする。
スクリプトは引数を省くと`build-incremental windows path`が示す木の`bin`を検査する。

Windowsは正式版Qtだけを使う。Qtの定義は`nix/windows/krita.nix`の`qt`
（nixpkgsの`qt6Packages`のMinGW交差構築）を使う。依存だけの出力
`windows-dependencies`は、Qt・KDE Frameworks・コーデックをアプリの束ねから分けて
構築する。中断しても、完了した依存はストアに残り、`librepaint-windows-archive`の
再実行はその続きから進む。正式版QtにはANGLEがないため、desktopのOpenGLだけを使う。
HDR（`setTextureColorSpace`）は正式版にないAPIなので、`HAVE_HDR`を強制せず、
CMakeの検出結果に任せる。

パッケージ構築は`scripts/platform/audit-windows-package.py`を実行し、全PEファイルが
x86_64であること、DLLのベース名が一意であること、各インポートが同梱DLLまたは
WindowsのシステムDLLとして解決することを確認する。同梱DLLは製品の探索先である
`bin`から解決する。Visual C++の実行時DLLも同梱依存として検査する。
主要画像形式、Python／PyQt／SIP、G'MIC、FFmpeg／MLTの実行時部品の収録と、
製品実行時に不要な開発・試験用成果物の除外も同じ検査の契約とする。
`scripts/platform/check-release-assets`はWindows ZIPを展開し、公開前と公開後にこの検査を再実行する。

WindowsのJPEG XL依存は`flake.nix`のMinGW向けlibjxl定義が所有する。
構築、開発用依存集合、配布物は同じ定義を使用する。
MinGW版は[Issue #68](https://github.com/serika12345/librepaint/issues/68)に対応する
暫定設定でAVX2・AVX-512経路を無効化し、SSE経路を使用する。当該経路の復号と
可逆往復がWindows実機で成功した時点で、この設定を除去する。

Windows実機でのコマンドライン検証はコンソール入口`bin/LibrePaint.com`を使う。
JPEG XL依存の変更は、固定JXLのPNG書出しと、可逆設定のPNG→JXL→PNGの往復を
実行し、基準画像との全画素一致を確認する。
`--resource-location`は検証用のリソースとデータベースの保存先を指定する。
アプリケーション設定はWindowsユーザーの設定先を使用する。

```powershell
.\bin\LibrePaint.com --version
.\bin\LibrePaint.com --nosplash --resource-location <検証用リソース先> `
  --export --export-filename <出力PNG> <固定JXL>
```

`winquirks/unistd.h`を変更した場合は、対象WindowsのVisual Studio開発者環境でMSVC契約を
構築して実行する。

```powershell
cmake -S winquirks/tests -B build/winquirks-msvc -A x64
cmake --build build/winquirks-msvc --config RelWithDebInfo
ctest --test-dir build/winquirks-msvc -C RelWithDebInfo --output-on-failure
```

この契約はWindowsのプロセス・利用者・標準ストリーム識別子、`readlink()`の失敗条件、
`sleep()`の待機時間を検査する。

すべてのデスクトップ成果物で、起動、描画、保存・再読込、プラグイン読込を対象OS上で確認する。
署名と包装を変更した場合は、その完成物で同じ操作を確認する。

## Android

x86_64 Linuxで`arm64-v8a`または`x86_64`向けに構築する。後者はWaydroidでも試験できる。
SDK／NDK、Qt／KF、JDK／Gradleの固定値は[nix/android](../../nix/android)、
ソースを共有するiOS依存マニフェスト、`flake.lock`、`nix/android/gradle-deps.json`を参照する。

### APKとAAB

```sh
build-incremental android configure
build-incremental android plan krita
build-incremental android build krita
build-incremental android package-product
build-incremental android-x86_64 build krita
```

Qt 6の`androiddeployqt`が`packaging/android/apk`を使い、
`create-apk-krita`と`create-aab-krita`で包装する。ABIごとの個別環境を初回に開く場合は
`nix develop .#librepaint-android`または`nix develop .#librepaint-android-x86_64`を使う。
端末試験後のクリーンな成果物は次で作成する。

```sh
nix build .#librepaint-android
nix build .#librepaint-android-x86_64
```

各出力の`result/LibrePaint-<ABI>.apk`と`.aab`を使用する。構築時にABI、ELF、16 KiB整列、
単一の共有C++実行時ライブラリー、Qt 6／KF6、プラグイン、資源、Manifest、SDK条件を監査する。
製品成果物の監査は、ライブラリ間で型判定または例外捕捉に使うC++型情報が
所有ライブラリに一意に定義されていることも確認する。
共有ライブラリ間の`dynamic_cast`、`typeid`、例外捕捉を追加するときは、
型情報の所有ライブラリを定め、`audit-android-cross-library-rtti.py`の監査対象に加える。
仮想関数呼出しだけに使う型や、型判定が一つのライブラリ内で完結する型は監査対象外とする。

依存物だけの診断・キャッシュ準備には、`android-source-dependencies`、`qtbase-android`、
`android-kf6`、`android-application-dependencies`、`android-dependencies`のNix出力を使う。
x86_64版は順に`android-x86_64-source-dependencies`、`qtbase-android-x86_64`、
`android-x86_64-kf6`、`android-x86_64-application-dependencies`、`android-x86_64-dependencies`。

Qtのプラットフォームプラグイン`qtforandroid`は、`nix/android/qt-platform-plugin.nix`で
パッチを当てて単独で構築し、APKとAABの組み立てでqtbaseのプラグインと置き換える。
プラグインの修正は`nix/android/patches`に置き、この派生物の`patches`に加える。
この分け方により、プラグインの修正でQtのモジュール、依存物、アプリのライブラリは
再構築されない。`package-test`の試験用APKには、qtbaseのプラグインがそのまま入る。

### 文書フォルダーとサムネイル

`LibrePaintDocumentsProvider`で、アプリの文書フォルダーがシステムのファイル選択と
「Files」アプリにアプリ名の保存先として表示される。対象は`getExternalFilesDir`の
フォルダーで、`.kra`、`.krz`、`.ora`には文書の中の保存済みのプレビュー画像が、
`.procreate`にはProcreateが保存した`QuickLook/Thumbnail.png`が、`.clip`には
CLIP STUDIO PAINTが表`CanvasPreview`に保存したPNGがサムネイル
として表示される。「Files」アプリのリスト表示では画像と動画の種類だけに
サムネイルが表示されるため、これらの文書のサムネイルはグリッド表示で確認する。Androidではファイルを持つプロバイダーにサムネイルが問い合わせ
られるため、共有ストレージに置いた文書のサムネイルは、その保存先を持つシステム
側の提供になる。実機では次のコマンドで保存先と一覧を確認する。

```sh
adb shell content query --uri content://io.github.serika12345.librepaint.dev.documents/root
adb shell content query --uri content://io.github.serika12345.librepaint.dev.documents/document/root/children
```

### 端末試験と導入

```sh
build-incremental android-x86_64 package-test KisCurveOptionModelTest
adb connect <Waydroidまたは実機の接続先>
build-incremental android-x86_64 run-test KisCurveOptionModelTest [adb-serial]
```

ARM64では`build-incremental android run-test KisCurveOptionModelTest [adb-serial]`を使う。
試験は対象と実行時依存物を専用APKに包装し、`data/`をアプリ専用外部領域へ展開して実行する。
処理は端末ABI確認、試験用複製への署名、導入、Activity起動、結果回収、停止、試験パッケージ削除まで行う。
xUnit XMLとlogcatは構築木の`test-results/<target>/`へ保存する。

共有ライブラリ間のジョブ受け渡しは、対象ABIで次の契約を実行して確認する。

```sh
build-incremental android-x86_64 run-test FreehandStrokeContractTest [adb-serial]
build-incremental android-x86_64 run-test FilterStrokeLibraryBoundaryContractTest [adb-serial]
```

ARM64では`android-x86_64`を`android`に置き換える。

Androidの文書選択画面を通る保存・読込経路を変更した場合は、次の契約で
空白を含む文書名のURIと保存データの往復を確認する。

```sh
build-incremental android-x86_64 run-test KisAndroidContentUriContractTest [adb-serial]
```

クラッシュ処理を変更した場合は、ARM64実機で実コールバックとバックトレース生成を検査する。

```sh
build-incremental android run-test KisAndroidCrashHandlerContractTest [adb-serial]
build-incremental android run-test KisCrashSignalHandlerSetupContractTest [adb-serial]
```

前者は子プロセスで`handler_init()`を実行してSIGTERMを送信し、unwindstackが生成した
先頭フレームを含むクラッシュ記録とシグナル終了を確認する。後者は代替シグナルスタック、
コールバック設定、以前の動作の保存と復元を確認する。

### GitHub Releases向けAPK

公開版のアプリ識別子は`io.github.serika12345.librepaint`、表示名は`LibrePaint`。
Javaの名前空間`org.krita`とネイティブ対象`krita`はコード内の名前として維持する。
版番号と最小Android版は[Gradle定義](../../packaging/android/apk/build.gradle)が所有する。
公開するABIは`arm64-v8a`と`x86_64`で、
利用者は対応する一方のAPKをGitHub Releasesから取得する。
公開案内には操作を確認した端末・Android版を別に記載する。
次の公開版ではこのアプリ識別子と配布証明書を維持し、Gradleの`versionName`を
Releaseの版に合わせ、`versionCode`を前回より増やす。

所有者は`librepaint-release`という別名のPKCS12配布鍵をリポジトリ外で生成し、
原本と暗号化した復旧用コピーを別々に保管する。鍵の有効期間は25年以上にする。
Linuxの署名用シェル、またはJDK 17を含むNix一時シェルで次を実行し、
鍵のパスワードは対話入力で設定する。

```sh
keytool -genkeypair -keystore <リポジトリ外の場所>/librepaint-release.p12 \
  -storetype PKCS12 -alias librepaint-release -keyalg RSA -keysize 4096 \
  -validity 10000 -dname "CN=LibrePaint Android Release, O=LibrePaint, C=JP"
keytool -list -v -keystore <リポジトリ外の場所>/librepaint-release.p12 \
  -alias librepaint-release
```

公開証明書のSHA-256指紋を記録し、GitHubの`android-release`環境に
`ANDROID_RELEASE_CERT_SHA256`という変数として登録する。同環境を`develop`からの
手動実行に限定し、所有者の承認を必要とする。鍵本体はbase64で
`ANDROID_RELEASE_KEYSTORE_BASE64`、パスワードは
`ANDROID_RELEASE_STORE_PASSWORD`と`ANDROID_RELEASE_KEY_PASSWORD`という
環境の秘密情報に登録する。秘密情報の値、原本、復旧用コピーはIssue、ログ、
リポジトリ、Nix storeに配置しない。
実際の保管先、復旧方法、登録状況も機微情報として会話内で扱い、
Issue、Projects、追跡文書には一般化した手順だけを記載する。

固定したソースのタグ・コミットを確認し、NixOSで両ABIの未署名APKを構築する。
同じソースから`librepaintUpdateBaseline`のGradleプロパティを指定し、
Gradle定義にある内部更新試験用の版も包装する。
この先行版は公開しない。両方のNix出力が同じABIのネイティブ成果物を再利用する。
Release準備中はネイティブ中間出力を後続の包装でも再利用できるよう、
現行作業ツリーの`build/nix-profiles`に一時的な参照を置く。
下書きReleaseへの受け渡しと検査が済んだら、`result-*`とこの中間出力の参照を
削除し、日常の増分構築木、開発環境、共有コンパイラキャッシュを保持する。

```sh
mkdir -p build/nix-profiles
nix build .#librepaint-android-native \
  --out-link build/nix-profiles/android-native-arm64
nix build .#librepaint-android-x86_64-native \
  --out-link build/nix-profiles/android-native-x86_64
nix build .#librepaint-android --out-link result-android-arm64
nix build .#librepaint-android-x86_64 --out-link result-android-x86_64
nix build .#librepaint-android-update-baseline --out-link result-android-arm64-update-baseline
nix build .#librepaint-android-x86_64-update-baseline --out-link result-android-x86_64-update-baseline
```

下書きReleaseへ次の4個の未署名APKと、そのSHA-256を列挙した
`SHA256SUMS.android-unsigned`を添付する。基準版も同じ固定ソースから作る。

```text
LibrePaint-<タグ>-arm64-v8a-unsigned.apk
LibrePaint-<タグ>-x86_64-unsigned.apk
LibrePaint-<タグ>-update-baseline-arm64-v8a-unsigned.apk
LibrePaint-<タグ>-update-baseline-x86_64-unsigned.apk
```

作業用ディレクトリーへ4個のAPKを上記の名前でコピーし、そのディレクトリーで
`sha256sum *-unsigned.apk > SHA256SUMS.android-unsigned`を実行する。
固定コミットを指すタグを用意して、変更点を記した説明文とともに下書きを作る。
以下の`<タグ>`は`v`付きのリリースタグ、`<版番号>`は`v`を除いた版番号、
`<version-code>`はGradle定義の公開版`versionCode`を指定する。

```sh
gh release create <タグ> --draft --verify-tag \
  --title "LibrePaint <タグ>" --notes-file <説明文ファイル>
gh release upload <タグ> <作業用ディレクトリー>/*-unsigned.apk \
  <作業用ディレクトリー>/SHA256SUMS.android-unsigned
gh workflow run sign-android-release.yml --ref develop \
  -f tag=<タグ> -f source_commit=<タグのコミットSHA> -f version_code=<version-code>
```

GitHub Actionsの`workflow_dispatch`は[ワークフローが既定ブランチにも存在すること](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/manually-run-a-workflow)を要求する。
リポジトリの既定ブランチ`master`にも同じ署名ワークフローを置き、
ジョブの`develop`条件で署名の実行元を限定する。
`sign-android-release.yml`を`develop`から手動起動し、タグ、対応する40桁の
コミットSHA、`<version-code>`を入力する。所有者が`android-release`環境の実行を承認すると、
CIは入力コミットをチェックアウトし、下書きとタグ、入力ハッシュ、APKの識別子・版番号、ABI、資源、ELF、
16 KiB整列を確認し、配布鍵で署名する。署名後にも同じ監査と証明書指紋を検査する。
完成した両ABIのAPK、内部更新試験用APK、`SHA256SUMS.android`を下書きへ置き、
未署名入力を下書きから除く。署名用ツールは`nix develop .#android-release`が供給する。

下書きの完成APKをARM64実機とx86_64 Waydroidへそれぞれ新規導入し、起動、
新規文書、描画、保存・再読込、書き出し、画面回転、休止・復帰、終了を確認する。
別に内部更新試験用APKで作品を作成・保存してから完成APKで上書き更新し、
作品データの保持と再読込を確認する。既存Kritaとの同時導入も確認する。
導入前に対象端末の機種とAndroid版を取得し、各操作の結果とともに会話で報告する。
公開する検証情報は必要な範囲に絞り、Issueへの反映は依頼と文面承認を経て行う。

```sh
adb -s <端末番号> shell getprop ro.product.model
adb -s <端末番号> shell getprop ro.build.version.release
adb -s <端末番号> install <完成APK>
adb -s <端末番号> logcat
```

更新試験は初期状態に戻した検証環境で行う。先行版で作品を保存した後に完成版を
上書き導入し、版番号と作品の再読込を確認する。

```sh
adb -s <端末番号> install <内部更新試験用APK>
adb -s <端末番号> install -r <完成APK>
adb -s <端末番号> shell dumpsys package io.github.serika12345.librepaint
```

WindowsのZIP、LinuxのAppImage、iOSのIPA、macOSのDMGも同じ版番号で揃え、
各成果物の対象プラットフォームの検査結果を確認する。WindowsとLinuxは
x86_64 Linux、iOSとmacOSはApple SiliconのmacOSで構築する。
各出力をアップロードする端末の同じ作業用ディレクトリーに集め、
IPAとDMGは版番号を付けた名前で添付する。

```sh
nix build .#librepaint-windows-archive --out-link result-windows-release
nix build .#librepaint-linux-appimage --out-link result-linux-release
nix build .#librepaint-ios-ipa --out-link result-ios-release
gh release upload <タグ> \
  <作業用ディレクトリー>/LibrePaint-<版番号>-x86_64-windows.zip \
  <作業用ディレクトリー>/LibrePaint-<版番号>-x86_64.AppImage \
  <作業用ディレクトリー>/LibrePaint-iOS-<タグ>-unsigned.ipa \
  <作業用ディレクトリー>/LibrePaint-<版番号>-aarch64-macos.dmg
```

内部更新試験用APKを下書きから削除し、
公開対象が両ABIの完成APK、`SHA256SUMS.android`、他4平台の成果物だけであることを
確認してから手動公開する。ReleaseにはABI、Manifestが定める最小Android版、
実操作を確認したAndroid版、ADB導入方法、変更点、タグ・コミット、完成APKのSHA-256を記す。
公開前と公開後には署名用シェルで次を実行し、両APKの再取得、
`SHA256SUMS.android`、署名証明書、APK構成と他4平台の添付を照合する。

```sh
nix develop .#android-release --command bash \
  scripts/platform/check-release-assets <タグ> <version-code> <公開証明書のSHA-256>
```

添付前の公開候補は、同じ検査の第4引数へ候補ディレクトリーを渡して検証する。
同ディレクトリーに7個の公開成果物と`RELEASE_NOTES.md`を配置する。説明文には
タグ、対応コミット、APKとDMGのSHA-256を記載し、配布処理を更新した場合は、その
ソースの対応コミットも記載する。検査は候補を入力として一時領域へ展開し、
公開済み成果物と同じ依存、構成、署名、版番号、ハッシュの条件を適用する。

```sh
scripts/platform/check-release-assets <タグ> <version-code> \
  <公開証明書のSHA-256> <候補ディレクトリー>
```

macOSでLinux AppImageを検査するときは、大小文字を区別するファイルシステムの
作業領域の絶対パスを`TMPDIR`へ指定する。Windowsの検査にはPEを解析できる`objdump`を
`WINDOWS_OBJDUMP`へ指定する。次の例では検査後に一時ボリュームを取り外す。

```sh
hdiutil create -size 8g -fs 'Case-sensitive HFS+' -type SPARSEBUNDLE \
  -volname LibrePaintReleaseInspection <作業領域>/inspection.sparsebundle
mkdir -p <作業領域>/inspection-mount
hdiutil attach -nobrowse -mountpoint <作業領域>/inspection-mount \
  <作業領域>/inspection.sparsebundle
mkdir -p <作業領域>/inspection-mount/tmp
TMPDIR=<作業領域>/inspection-mount/tmp WINDOWS_OBJDUMP=<PE解析器> \
  scripts/platform/check-release-assets <タグ> <version-code> \
  <公開証明書のSHA-256> <候補ディレクトリー>
hdiutil detach <作業領域>/inspection-mount
```

公開操作は`gh release edit <タグ> --draft=false`。公開後に同じ検査を再実行する。

検証結果は会話で報告する。Issue #70への反映は依頼と文面承認を経て行う。

### Android依存物の更新

Gradle依存物は同じAGP、AndroidX、SDKの最小プロジェクトで応答とハッシュを更新する。
包装時に解決される依存物も記録した後、ネットワークなし構築と両ABIを検証する。

```sh
gradle_update_script="$(nix build --no-link --print-out-paths \
  .#librepaint-android.gradleDepsUpdate)"
"$gradle_update_script"
```

ActivityはQt初期化前に`QT_ANDROID_DISABLE_ACCESSIBILITY=1`を設定する。
Qt 6.11.1のアクセシビリティ照会とOpenGL画面作成の競合を避ける互換性設定である。
[QTBUG-140490](https://qt-project.atlassian.net/browse/QTBUG-140490)、
[QTBUG-140674](https://qt-project.atlassian.net/browse/QTBUG-140674)、
[修正案735089](https://codereview.qt-project.org/c/qt/qtbase/+/735089)を参照する。
依存Qtの更新時は修正の取り込みを確認し、設定解除後のダイアログとアクセシビリティ操作を
実機で反復検証する。競合が解消されていることを確認して互換性設定を解除する。

## iOS／iPadOS

### MacとXcodeの準備

Apple Silicon Mac、Nix 2.31以降、`/Applications/Xcode.app`に固定版Xcodeを用意する。
正確な版は[packaging/ios/versions.env](../../packaging/ios/versions.env)が所有する。
IPAはarm64、iOS／iPadOS 17以降のiPhoneとiPadを対象とし、iPhoneでも既存のiPad画面を使う。

Nixデーモンの設定は次とし、Xcodeは`__impureHostDeps`を宣言する派生物だけへ公開する。
`sandbox-paths`へのXcode追加は全派生物へ公開されるため使用しない。

```nix
nix.settings.sandbox = true;
nix.settings.sandbox-fallback = false;
nix.settings.extra-allowed-impure-host-deps = [
  "/Applications/Xcode.app"
];
```

依存物やホストの診断を行うセッションでは、初回にiOSシェルを開き、検査する。
以後の診断は同じシェルを使う。利用者キャッシュに書けない環境は、起動時に
`XDG_CACHE_HOME="$PWD/.cache/nix"`を指定する。

```sh
nix develop .#librepaint-ios
packaging/ios/scripts/check-host.sh
```

### 増分構築とIPA

```sh
build-incremental ios path
build-incremental ios bootstrap
build-incremental ios plan
build-incremental ios build
```

`bootstrap`は新しい構成の最初に一度実行する。通常の`build`と`deploy`は200工程を超える
計画を拒否する。大きい構成変更では計画を確認して`bootstrap`で基準を更新する。
閾値の明示変更には`KRITA_IOS_INCREMENTAL_MAX_STEPS`を使う。
共通入口は`packaging/ios/scripts/build-librepaint-incremental.sh`へ委譲する。

クリーンなアプリと未署名IPAは次で作成する。IPA出力は必要なアプリ・依存物も構築する。

```sh
nix build .#librepaint-ios-app --out-link build-ios/nix-results/librepaint-ios-app
nix build .#librepaint-ios-ipa --out-link build-ios/nix-results/librepaint-ios-ipa
```

出力はそれぞれ`LibrePaint.app`と`LibrePaint-iOS-unsigned.ipa`。
アプリの構築では、`config-gsl.h`の`HAVE_GSL`と`config_convolution.h`の`HAVE_FFTW3`の定義、
`gsl-ios`と`fftw-ios`の静的ライブラリーの参照、実行ファイルに含まれるGSLとFFTWのシンボルが検査される。
MLTについても`config-mlt.h`の`HAVE_MLT`、`mlt-ios`と`sdl2-ios`の参照、MLTの4つのモジュールの登録関数、
FFmpegとSDL2のシンボル、アプリの`share/mlt-7`のプロファイルが検査される。
Apple ID、署名鍵、プロビジョニング、端末認証情報はローカルの署名環境で管理する。

### AltStoreへの配備

端末をUSB接続し、ロック解除、Macへの信頼、開発者モードを設定する。
端末のAltStoreを設定し、MacでAltServerを起動する。両者がローカルネットワークで通信できる状態で実行する。

```sh
xcrun devicectl list devices
build-incremental ios deploy [device-id]
```

省略時は最初の利用可能なCoreDeviceを選ぶ。増分構築、バイナリー・静的資源・インストールデータの
検査、IPA生成、AltStore署名・導入、起動、ログ回収を順に行う。
タイムスタンプ付きIPAと`librepaint.log`は`build-ios/deploy/`へ保存する。
`deploy-altstore.sh --skip-build`は正確な構築木を渡す内部呼出しで使用する。

配備先は`KRITA_IOS_DEVICE`、版は`KRITA_IOS_BUNDLE_VERSION`、通信ポートは
`KRITA_IOS_DEPLOY_PORT`、起動待機は`KRITA_IOS_LAUNCH_SETTLE_SECONDS`でも指定できる。
配備の最後に使用中のNix入力を保護し、空き容量が閾値未満ならキャッシュ保守を行う。

### サムネイルの拡張

`.kra`、`.krz`、`.ora`の「ファイル」アプリのサムネイルは、Quick Lookのサムネイルの
アプリ拡張`PlugIns/LibrePaintThumbnail.appex`で提供する。ソースは`krita/integration/`で
macOSと共有し、`thumbnail/Info.ios.plist.in`だけを分けている。拡張は`krita`の
ターゲットと一緒に構築され、アプリの中に直接リンクされる。IPAの検査では、拡張の実行
ファイルの有無と実行の権限が確かめられる。

iPadOSでは、拡張に書かれた型の識別子とファイルの型が完全に一致した場合に限って拡張が
使われる。同じ型を書いた拡張が2つあると、どちらが使われるかは一定しない。`.procreate`の
型はProcreateの拡張に任せるため、LibrePaintの拡張と型の宣言には入れない。`.clip`の
型もCLIP STUDIO PAINTのiPad版が書き出しているため、読み込みだけに対応する。

アプリ拡張の署名には、アプリとは別のプロビジョニングプロファイルが要る。識別子は、
アプリの識別子の後に`.thumbnail`を付けたものである。`install-dev.sh`では、拡張の
プロファイルがない場合に警告が表示され、拡張を外したアプリが導入される。
プロファイルは、Xcodeの自動署名でその識別子の拡張を含むアプリを端末向けに構築すると
作られる。この操作でApple IDに新しいApp IDが登録される。

シミュレーターでは署名のプロファイルが要らない。`krita/integration/`は、`krita`という
名前のアプリのターゲットを持つCMakeのプロジェクトから`add_subdirectory`で読み込めるため、
`-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator`で拡張だけを構築できる。
そのアプリの`Info.plist`には`krita/Info.ios.plist.in`を使う。`simctl install`で導入し、
別のアプリから`QLThumbnailGenerator`で要求した結果を、文書の中の画像と比べる。

### 予測の線の実機での確認

iOSの予測タッチから作る線を実機で確かめる。端末の準備と接続はAltStoreへの配備と同じである。

```sh
packaging/ios/scripts/check-prediction.sh [device-id]
```

省略時は最初の利用可能なCoreDeviceを選ぶ。導入済みのLibrePaintを再起動し、記録を
`Library/Application Support/latency.csv`へ書く。案内に従い、新しい画像にApple Pencilで線を20本以上描く。
速く描いて止める線と、ゆっくり描く線を混ぜる。待ち時間は`KRITA_IOS_PREDICTION_SECONDS`で決まり、既定は120秒である。
待ち時間の間は30秒ごとに残りの秒数を表示する。記録と`librepaint.log`は`build-ios/deploy/prediction-<日時>.csv`と
`.log`へ回収する。

判定では、iOSの予測の線の記録、200以上の更新のキー、99%以上の一致率、点を持つOSの項目、描いた予測点、
予測点の消去を確かめる。条件を満たさない場合は`ANOMALY`行を標準エラーへ書く。終了コードの意味は次のとおりである。

- 0:すべての条件を満たす。
- 1:いずれかの条件を満たさない。
- 2:引数が誤っているか、導入済みのアプリが見つからない。
- 3:記録またはログを回収できない。

### ペン入力から表示までの遅れの計測

USBでMacにつないだiPadで、合成したApple Pencilの線をLibrePaintに描かせ、入力から表示までの遅れを測る。
Macでは、iPadの画面を取り込みながら手順を進める。結果は他の環境と同じ`inject.csv`と`capture.csv`になり、
`capture_analyze.py`で解析する。この機種のiPadはペン先のホバーを検知できないので、計測の対象はインクの線だけである。

準備は次のとおりである。

- 実機の計測にもXcodeのiOSプラットフォームが要る。入っていない場合は`xcodebuild -downloadPlatform iOS -architectureVariant arm64`で入れる。
- iPadの設定のデベロッパの項目でUI Automationを有効にする。最初の実行で求められたらiPadでパスコードを入力する。
- 試験用のアプリに署名する開発チームを環境変数`IPAD_DEVELOPMENT_TEAM`で渡す。
- 最初の実行でMacにカメラの利用の確認が出たら許可する。iPadの画面の取り込みは、macOSではカメラの装置として扱われる。
- 取り込みでフレームが届かない場合は、iPadのケーブルを一度抜いて差し直す。差し直すとUSBの接続が画面の取り込み用に切り替わる。

LibrePaintは増分構築で作ったIPAに開発用のプロファイルで署名して入れる。プロファイルは
識別子`local.librepaint.ipad.xcodedev`のアプリをXcodeの自動署名で端末向けに構築すると作られる。

```sh
KRITA_IOS_IPA_ONLY=1 build-incremental ios deploy [device-id]
scripts/perf/ipad-pen/install-dev.sh build-ios/deploy/LibrePaint-iOS-<版>.ipa <device-id>
IPAD_DEVELOPMENT_TEAM=<チーム> scripts/perf/ipad-pen/run-ipad.sh NAME RUNS OUT_DIR
python3 scripts/perf/pen-latency/capture_analyze.py OUT_DIR/NAME-*
```

`KRITA_IOS_IPA_ONLY=1`を付けるとAltStoreへの配備の手順はIPAを`build-ios/deploy/`へ書いたところで終わる。
`run-ipad.sh`の手順は次のとおりである。

1. 試験用のアプリPencilProbeとそのUIの試験を構築し、3点を叩く較正でパネル本来の縦向きの座標からウィンドウの座標への写像を求める。
2. LibrePaintを新しい2048×1536の画像と計測の記録で起動し、取り込んだ画面からキャンバスを見つける。キャンバスの中に`trajectory.py`の線を置いた計画を作る。
3. 回ごとにLibrePaintを起動し直す。取り込みを始め、PencilProbeの点滅、線の再生、2回目の点滅の順に進める。計測するアプリがPencilProbe自身の場合は、1回目の点滅を起動の前に置く。点滅で同じアプリが終了するため、記録を2回目の点滅の前に回収する。
4. LibrePaintの記録からApple Pencilの各点の時刻と位置を読む。時計の差で時刻をMacの時計に直して`inject.csv`を書く。

線を描くには、Recapで合成したペンのイベントの列を試験の実行役からtestmanagerdの再生の受け口へ直接渡す。
XCTestの公開の機能では指のタッチしか合成できず、再生の公開の入口は一般の開発者の端末では断られる。
LibrePaintではApple Pencilのタッチを受けるたびに計測の記録へ`ios_pencil_sample`の行が書かれる。
この行にはOSの時刻と位置が入る。計測の起動では`LIBREPAINT_SKIP_AUTOSAVE_RECOVERY=1`を渡し、
強制終了で残った自動保存の復元の確認を飛ばす。

時計の差は点滅で求める。PencilProbeでは1秒あたり120回の表示の13回ごとに画面が白と黒に切り替わり、
各切り替えの表示の予定時刻がiPadの時計で記録される。Macで取り込んだフレームの時刻との差の中央値が、その時点の時計の差である。
取り込みは1秒あたり60回なので、切り替えの半分は1回分の8.3ミリ秒遅れて見える。予定時刻どおりに見えた側の組から差を求める。
2つの時計の進み方は100万分の50前後違い、取り込み側の時刻は約17秒ごとに0.8ミリ秒の段で補正される。
そのため、各点の差は線の前後2回の点滅の間で補間する。

計測の値には、取り込みの間隔による最大8.3ミリ秒の上乗せが入る。前後の比較では、変更の前と後の両方に同じ条件で入る。
ハイスピードカメラとの突き合わせによる絶対値の確認は、まだ行っていない。
`ANOMALY`行は点滅の組が足りない場合、時計の差の動きが100万分の200を超える場合、
LibrePaintの記録の点が計画より少ない場合に出る。

### ペン表示の参照アプリの計測

iPadOSが許す最速のペン表示をLibrePaintと同じ取り込みと解析で測る。参照の6方式を試験用のアプリPencilProbeに組み込み、起動引数`-reference <mode>`で選ぶ。方式は`metal-immediate`、`metal-displaylink`、`metal-predicted`、`metal-lowlatency`、`metal-immediate-present`、`pencilkit`である。`metal-lowlatency`と`metal-immediate-present`はiOS 18の`UIUpdateLink`で低遅延の配送を要求し、`metal-immediate-present`は即時表示も要求する。無料の開発プロファイルで実機に入るアプリは3つまでのため、参照のための別のアプリは作らない。`-reference`のない起動と`-flash`の起動では、従来のタッチの記録と時計の較正の動作を保つ。

```sh
IPAD_DEVELOPMENT_TEAM=<チーム> scripts/perf/ipad-pen/run-ipad.sh NAME RUNS OUT_DIR
IPAD_DEVELOPMENT_TEAM=<チーム> IPAD_APP_BUNDLE=local.librepaint.pencilprobe \
  IPAD_APP_ARGS='-reference metal-displaylink' SETTLE_SECONDS=4 \
  scripts/perf/ipad-pen/run-ipad.sh NAME RUNS OUT_DIR
python3 scripts/perf/ipad-pen/ipad_reference.py --json OUT_JSON OUT_DIR/NAME-*
```

`run-ipad.sh`の1回の呼び出しでは、1つのアプリだけを測る。LibrePaintは既定の起動引数で測り、参照の方式は`IPAD_APP_BUNDLE`と`IPAD_APP_ARGS`で選ぶ。方式ごとに呼び出しを分け、巡ごとに始めの対象をずらす。`ipad_reference.py`では、方式ごとに`inject.csv`と`capture.csv`から入力から表示までを求め、`ref_commit`の行がある方式では入力から描画の受け渡しまでと、受け渡しから表示までに分ける。`pencilkit`では描画の受け渡しの時刻を記録しないため、この2つを記録なしとする。取り込みは1秒あたり60回なので、表示の時刻には最大16.7ミリ秒の量子化が入る。

計測するアプリがPencilProbe自身の回では、時計の較正の点滅で同じアプリが終了する。そのため、点滅のバンドル識別子と計測するアプリのバンドル識別子が一致する回では、線の前の点滅を起動の前に置き、記録を線の後の点滅の前に回収する。LibrePaintの回では順序を変えない。

### LiveContainerへの導入

設定済みのLiveContainerへ`build-ios/nix-results/librepaint-ios-ipa/LibrePaint-iOS-unsigned.ipa`を
インポートする。iOS 26ではJITなしモードでの新規インポート・起動が確認されている。
IPAはディレクトリー`0755`、データ`0644`、実行形式`0755`へ正規化し、
読取り専用属性など、インポート後の修正・署名・片付けを妨げる属性を検査する。

過去の失敗で読取り専用の一時`Payload`が残ると、修正版IPAの読込み前に失敗する場合がある。
必要なアプリデータを保護し、LiveContainer側の残存状態を確認する。
具体的な画面操作による復旧手順の実機確認は[Issue #67](https://github.com/serika12345/librepaint/issues/67)で扱う。

### 依存物と最小アプリの診断

現在の依存物全体と利用側の最終リンクは次で検査する。
ソースからの構築を確認する場合は`--no-substitute`を追加する。

```sh
nix build .#ios-dependencies --no-link
nix build .#kf6-consumer-check --no-link
```

個別の診断用配置は次の順序で構築する。`build-dependencies.sh device harfbuzz`のように
名前を付けると対象と依存物に限定できる。

```sh
packaging/ios/scripts/build-dependencies.sh device
packaging/ios/scripts/probe-dependencies.sh device
packaging/ios/scripts/build-qt.sh device
packaging/ios/scripts/build-dependencies.sh device
packaging/ios/scripts/probe-qt.sh device
packaging/ios/scripts/build-frameworks.sh device
packaging/ios/scripts/probe-frameworks.sh device
packaging/ios/scripts/build-smoke.sh device
packaging/ios/scripts/build-smoke.sh simulator
```

実機とシミュレーターの配置を分け、静的アーカイブの全要素と試験用アプリのAppleプラットフォームを検査する。
Qtの再利用はソース、レシピ、Xcode／SDKの構成指紋で決める。Qt専用配置の再作成は
`build-qt.sh device --clean`。KF6の設定生成器はmacOS上で実行し、ライブラリーはiOSへリンクする。
依存定義は`packaging/ios/deps/dependencies.json`、`packaging/ios/frameworks/frameworks.json`、
`nix/ios/packages/`を参照する。

### プラグインと実機検証

採用する機能の正本は[initial-plugin-profile.json](../../packaging/ios/manifests/initial-plugin-profile.json)。
プラグインを追加・削除した場合は目録を再生成する。

```sh
python3 packaging/ios/scripts/inventory-plugins.py
```

目録は`packaging/ios/manifests/plugins.json`と`dependencies.json`、構築物は`build-ios/`、
コマンドログは`logs/ios/`にある。ソース内の権利表記と
[資産の採用・帰属資料](../ios/non-code-assets.md)を維持する。

実機試験は端末、ビルド、設定、ファイル、試験時間を固定し、構築成功・IPA検査・操作の結果を分けて記録する。

| 変更範囲 | 実機で確認する操作 |
| --- | --- |
| 描画・入力 | Pencilの押下・移動・解放、筆圧・傾き、指との分離、ダブルタップ、アンドゥ／リドゥ |
| キャンバス・タッチ画面 | 通常ピンチ・回転、クイックピンチ、割込み、画面回転、ツールバー下への全体表示、通常画面への復帰 |
| ファイル保存 | KRA／ORA／PNG／JPEGをアプリ内と外部Files提供元へ保存・再読込し、寸法・画素・文書内容を確認 |
| バックアップ・復旧 | バックアップ有無、既存文書の上書き、自動保存、提供元の失敗、完成済み一時書出しの保持 |
| OSライフサイクル | 前景復帰、休止中の回転、未保存文書、メモリー警告、キャンバス再表示と描画再開 |
| 機能・資源追加 | 対象ツール・ドッカー・形式・バンドルの実操作、登録と読込み |

実施済み結果と残る受入れは会話で報告する。
[Issue #67](https://github.com/serika12345/librepaint/issues/67)と子Issueへの反映は依頼と文面承認を経て行う。
採用プロファイルにはPython／PyQt、G'MIC、PrintSupport、外部プロセス型の媒体処理を含めない。
これらはiOSで実行環境や製品側対応が必要なため、専用作業として扱う。iPhone専用画面と
App Store向け配布・製品署名も対応する受入れ範囲を定めて進める。

iPadOSの制約に合わせて実装を選んだ機能は次のとおりである。

- ストーリーボードのドッカーは、PDFをQtGuiの`QPdfWriter`で書き出す。
- テキストツールとテキストのプロパティのドッカーはQt Quickで動く。QMLのモジュールは実行ファイルに静的に組み込まれ、描画は`QT_QUICK_BACKEND=software`で行われる。QMLのモジュールを追加した場合は、`krita/CMakeLists.txt`の`QT_QML_IMPORT_SCANNER_EXTRA_ROOT_PATHS`にソースのディレクトリーを加える。
- テキストのフォントは、アプリに同梱した`krita/data/fontconfig/fonts-ios.conf`をFontconfigが読んで`/System/Library/Fonts`から探す。索引はアプリのキャッシュのディレクトリーに保存される。
- アニメーションのレンダリングとレコーダーの動画の書き出しでは、MP4/H.264を`KisAppleVideoWriter`が`AVAssetWriter`で符号化し、GIFをFFmpegのライブラリーで符号化する。レコーダーの途中の画像は、書類フォルダーの`Recordings`に保存する。

`KisAppleVideoWriter`の契約テストは、起動中のiPadOSのシミュレーターで実行する。書き出したMP4が`AVAssetReader`で読み戻され、寸法、フレーム数、時刻、色、音声の長さが検査される。

```sh
packaging/ios/scripts/check-video-writer.sh simulator [device]
packaging/ios/scripts/check-video-writer.sh macos
```

## 保守

### Nix環境とキャッシュ

依存物、製品コンパイル、アプリ包装、署名、配備を変更頻度と権限に沿って分離する。
日常の編集は既存のNinja木とキャッシュを使い、成果物の検査時に名前付きNix出力を構築する。

大きな作業でローカルFlakeを意図的に再評価する前後は、未使用ソースの件数と容量を比較する。

```sh
nix-store --gc --print-dead | rg -- '-(source|librepaint-source)$' | wc -l
nix-store --gc --print-dead | rg -- '-(source|librepaint-source)$' \
  | xargs nix path-info --json -S | jq 'map(.narSize // 0) | add'
```

想定外の増加時は評価済みプロファイルへ戻し、原因・増加量・再開条件を会話で報告する。
ローカルの容量や保存物の詳細は会話内で扱う。
削除は対象の未使用パスを特定し、利用中のプロファイル、主増分構築木、共有キャッシュを保護してから行う。

iOSのローカルバイナリキャッシュは次の入口で保存・復元する。

```sh
packaging/ios/scripts/publish-nix-cache.sh .#zlib-ios
packaging/ios/scripts/restore-nix-cache.sh .#zlib-ios
```

既定の保存先は`build-ios/nix-binary-cache`。`KRITA_IOS_NIX_CACHE_URI`で私有ストアを指定でき、
ファイル以外の宛先には`KRITA_IOS_NIX_CACHE_SIGNING_KEY`も必要。
共有時はキャッシュと信頼する公開鍵をNixへ登録する。Apple由来の成果物は私有キャッシュで扱い、
Xcode／SDK／Clangの版ごとに分離する。署名の認証情報はローカル環境で管理する。

配備時の`maintain-build-cache.sh`は現在の構築グラフの入力を保護する。
依存レシピを固定し直す専用操作
`packaging/ios/scripts/bootstrap-ios-dependencies.sh --confirm-pinning-complete`は、
旧GCルートを解放し、**Nixストア全体のごみ収集**後に集約依存物を再構築する。
全レシピが固定・コミット済みで、削除範囲への承認を得た保守時に使う。

### 再構築の範囲

Nixは派生物の入力のハッシュで再構築を決める。入力にファイルを含む派生物は、そのファイルを使わなくても、
編集のたびに変わる。Krita本体のコンパイルはLinuxで約100分、Windowsで約85分かかるため、編集の種類ごとに
再構築される派生物を定め、次の3種類の検査で守る。

派生物は、プラットフォーム（Linux、Windows、Android、macOS、iOS）ごとに4区分に分ける。

| 区分 | 内容 | 入力 |
| --- | --- | --- |
| コンパイル | Krita本体をコンパイルして導入する。Linuxは`librepaint-linux-unwrapped`、Windowsは`librepaint-windows-unwrapped`、Androidは`librepaint-android-native`（ABIごと）、macOSは`librepaint-macos-unwrapped`、iOSは`krita-ios-app` | プラットフォーム別の構築用ソースと依存 |
| パッケージ化 | コンパイルの出力を配布物にする。Linuxのラッパーと AppImage、WindowsのZIP、AndroidのAPKとAAB、macOSのバンドル、iOSのIPA | コンパイルの出力と、各プラットフォームの組み立て定義 |
| 依存 | Qt、KDE Frameworks、サードパーティーライブラリー | 依存の定義と`flake.lock`。構築用ソースを含まない |
| 開発シェル | `nix develop`の環境 | 依存の定義。構築用ソースを含まない |

構築用のソース（`flake.nix`の`mkLibrepaintBuildSource`）は許可リスト方式で作る。全プラットフォーム共通で
`3rdparty_vendor`、`CMakeLists.txt`、`COPYING*`、`LICENSES`、`cmake`、`krita`、`libs`、`pch`、`pics`、
`plugins`、`po`、`qmlmodules`、`sdk`を含め、プラットフォーム別に次を足す。リストにないファイルは、新規に追加しても
どのコンパイルの入力にもならない。コンパイルが読むファイルを増やすときは、`flake.nix`の
`*BuildSourceEntries`へ足し、`scripts/rebuild-scope.json`に代表の編集を足す。

| プラットフォーム | 追加する入力 |
| --- | --- |
| Linux、Android | なし |
| Windows | `winquirks` |
| macOS | `packaging/macos/LibrePaint.icns` |
| iOS | `packaging/ios/manifests`と`packaging/ios/notices`のうちCMakeが導入する7ファイル |

名前が`tests`、`autotests`、`benchmarks`のディレクトリーは、全プラットフォームの構築用ソースから除く。製品の構築は
`BUILD_TESTING=OFF`で動くため、CMakeは`if(BUILD_TESTING)`の中でだけこれらのディレクトリーを読む。
`add_subdirectory`、製品ライブラリーのソース一覧、試験用マクロの呼び出しが、この条件の外でテストのパスを
読むことはない。Androidの配布物の検査（`scripts/platform/audit-android-package`）とiOSの静的資源の検査
（`packaging/ios/scripts/audit-static-dependency-resources.py`）は、構築用ソースと別の`lib.fileset`から読む。

編集の種類ごとの再構築範囲を次に示す。表の外の派生物は変わらない。検査用の`governance`派生物は`scripts/`と`docs/`を含む
方針用のソースを使うため、すべての編集で変わる。表は`scripts/rebuild-scope.json`から生成する
（`python3 scripts/check-rebuild-scope.py --render-table`）。

<!-- rebuild-scope:begin -->
| 編集の種類 | 代表の編集 | 再構築される派生物 |
| --- | --- | --- |
| Krita 本体のソース | `libs/image/kis_image.cc` | 全プラットフォームのコンパイル、全プラットフォームのパッケージ化 |
| テストのヘッダー | `sdk/tests/simpletest.h` | なし |
| テストのコード | `libs/resources/ui/tests/TestResourceUiContract.cpp` | なし |
| テストの CMake 定義 | `libs/image/tests/CMakeLists.txt` | なし |
| ベンチマーク | `benchmarks/kis_stroke_benchmark.cpp` | なし |
| 文書 | `docs/architecture/DEVELOPMENT.md` | なし |
| README | `README.md` | なし |
| リポジトリー管理の道具 | `scripts/verify-quick` | なし |
| scripts/ の新しいファイル | `scripts/rebuild-scope-probe.sh` | なし |
| リポジトリー直下の新しいファイル | `rebuild-scope-probe.txt` | なし |
| CMake のプリセット | `CMakePresets.json` | なし |
| 整形の設定 | `.clang-format` | なし |
| flake.nix のコメント | `flake.nix` | なし |
| AppImage の組み立ての道具 | `packaging/linux/appimage/build-image.sh` | なし |
| macOS の配備の道具 | `packaging/macos/macos-deploy.py` | なし |
| Android の試験実行器 | `packaging/android/testrunner/CMakeLists.txt` | なし |
| iOS の構築と配備の道具 | `packaging/ios/scripts/build-smoke.sh` | なし |
| Android の APK の定義 | `packaging/android/apk/build.gradle` | Androidのパッケージ化 |
| Windows のインストーラーの定義 | `packaging/windows/installer/installer_krita.nsi` | なし |
| iOS が同梱する権利表示 | `packaging/ios/manifests/non-code-licenses.md` | iOSのコンパイル、iOSのパッケージ化 |
| iOS の静的資源の検査 | `packaging/ios/scripts/audit-static-dependency-resources.py` | iOSのコンパイル、iOSのパッケージ化 |
| AppImage の検査 | `scripts/platform/audit-linux-appimage.py` | Linuxのパッケージ化 |
| AppImage の RPATH 整理 | `scripts/platform/clean-appimage-rpaths.py` | Linuxのパッケージ化 |
| Windows の配布物の検査 | `scripts/platform/audit-windows-package.py` | Windowsのパッケージ化 |
| Android の配布物の検査 | `scripts/platform/audit-android-package` | Androidのパッケージ化 |
| AppImage の組み立ての定義 | `nix/linux/appimage.nix` | Linuxのパッケージ化 |
| Windows の ZIP の組み立ての定義 | `nix/windows/default.nix` | Windowsのパッケージ化 |
| Android の APK の組み立ての定義 | `nix/android/default.nix` | Androidのパッケージ化 |
| iOS の IPA の組み立ての定義 | `nix/ios/ipa.nix` | iOSのパッケージ化 |
| macOS のバンドルの組み立ての定義 | `nix/macos/krita.nix` | macOSのパッケージ化 |
| Linux のコンパイルの定義 | `nix/linux/krita.nix` | Linuxのコンパイル、Linuxのパッケージ化 |
| macOS のコンパイルの定義 | `nix/macos/krita.nix` | macOSのコンパイル、macOSのパッケージ化 |
| Linux の開発シェルの定義 | `nix/linux/default.nix` | Linuxの開発シェル |
| テストのディレクトリーの新しいファイル | `libs/image/tests/rebuild_scope_probe.cpp` | なし |
| リポジトリー直下の新しいディレクトリー | `rebuild-scope-probe/probe.txt` | なし |
| 内容の変わらないコミット（コミットの識別子と日時だけが違う） | なし | なし |
<!-- rebuild-scope:end -->

表のうち、次の結合は現在の構造から生じる。Windowsのインストーラー定義（`packaging/windows/installer`）は、CMakeのオプション`KRITA_INSTALL_NSIS_INSTALLER`を切ったWindowsの構築が読まないため、コンパイルの入力にならない。

- `packaging/ios/scripts/audit-static-dependency-resources.py`は、iOSのアプリ派生物の`postInstallCheck`が実行する。IPAの派生物へ移すには、Xcodeのツールチェーンを`__impureHostDeps`で渡す必要がある。
- Krita本体のソースの中にある、プラットフォーム専用のディレクトリー（`libs/macosutils`など）と、`krita/data`・`po`・`pics`のデータは、コンパイルと同じ派生物に導入されるため、編集すると全プラットフォームのコンパイルが変わる。これらの残余は[#119](https://github.com/serika12345/librepaint/issues/119)で扱う。

コンパイルの入力に入るファイルの一覧は`nix/build-source.json`が正本である。`flake.nix`と`check-build-inputs.py`が同じファイルを読む。

検査は次の5種類で、編集の対象に応じて実行する。

```sh
python3 scripts/check-build-inputs.py             # 増分ビルドが読んだファイルがNixのソースに入るかの照合（verify-quick）
python3 scripts/check-build-configuration.py      # 増分ビルドとNixの設定の差の検査（verify-quick、LinuxとmacOS）
python3 scripts/check-test-gating.py              # テストを読むCMake定義の静的検査（verify-quick）
python3 scripts/check-test-gating.py --configure  # 構築用のLinuxソースをBUILD_TESTING=OFFで構成（verify）
python3 scripts/check-rebuild-scope.py            # 代表の編集ごとにdrvPathを比べる（verify）
```

`check-build-inputs.py`は、各OSの最新の増分ビルドの木から、コンパイラーが読んだヘッダー、`build.ninja`にあるソースとCMakeの入力、
導入されるファイルを集める。選別の一覧から漏れたファイルと、`git add`をしていないファイルがあると失敗する。増分ビルドの木がないOSは、
`no build tree`に表示する。意図して除くファイルは、スクリプトの`EXPECTED`へ理由とともに書く。

`check-build-configuration.py`は、CMakeが解決した後の設定を増分ビルドとNixの間で比べる。対象は、オプション、見つかったパッケージと機能、
生成された設定のヘッダー、製品のターゲット、導入先のフォルダーである。Nixの設定は`nix/build-configuration/<OS>.json`に記録してあり、
日常の検査ではNixを呼び出さない。意図した差は`nix/build-configuration/expected-differences.json`へ理由とともに書く。
一覧にない差、理由のない項目、実際の差がなくなった項目があると失敗する。依存、オプション、ターゲットを変更したときは、
変更したOSの開発機で次を実行して記録を更新する。Nixの構築のうち設定だけが実行され、約1分で終わる。

```sh
python3 scripts/check-build-configuration.py --update  # Nixの設定を記録し、増分ビルドと比べる
python3 scripts/check-build-configuration.py --nix     # 記録がNixの設定と一致するかを確かめる（verify）
```

iPadOSのIPAは、Nixの構築と`deploy-altstore.sh`のどちらでも`packaging/ios/scripts/check-ipa-assets.py`で検査される。
`installed-asset-licenses.json`の素材がすべて入っていることと、一覧にない素材が入っていないことを、ファイルの内容で照合する。

`check-rebuild-scope.py`は、HEADの上に一時インデックスで編集を適用した使い捨てのコミットを作り、`git+file://…?rev=<コミット>`の
Flakeを評価する。参照、ブランチ、作業ツリーは変わらない。未コミットの作業ツリーは評価しない。作業ツリーの評価では
`.gitattributes`の改行変換（`*.bat`はCRLF）で`packaging/android/apk/gradlew.bat`の内容が変わり、結果が正しくならない。
評価1回ごとにリポジトリー全体の複製（約0.5GiB）がNixストアにできる。`--probe <名前>`で探針を絞り、`--jobs`で並列数を変える。
構築は行わず、`nix build`の前に評価だけで再構築範囲を確かめられる。

### 依存の検査

構築の前に、依存の版の整合とキャッシュの利用を派生物のグラフだけで検査する。
検査は構築を行わない。規則と許可一覧は `nix/dependency-policy.json` が正本。

```sh
python3 scripts/platform/check-nix-deps.py --platform all
python3 scripts/platform/check-nix-deps.py --platform windows --json build/nix-deps.json
```

`--platform` は `linux`、`macos`、`windows`、`android`、`ios`、`all`（既定）。
`--save-graph` は取得したグラフを `<platform>-<n>.json` として保存し、
`--graph-dir` はそのディレクトリを読んで取得を省く。
`--cache-snapshot` は `{"<ハッシュ32文字>": true/false}` の JSON をキャッシュの代わりに使い、
`--save-cache-snapshot` は照会の結果を保存する。
`--json` は表示と同じ内容を JSON に書く。

出力はプラットフォームごとに、手元構築の件数（own、small、target、host）、
キャッシュの件数、host の違反、件数の超過、許可の警告、未使用の許可、判定不能、
版の違反と警告を並べ、最後に`結果: 合格`または
`結果: 不合格（host の違反 N 件、版の違反 M 件、件数の超過 K 件）`を出す。
終了コードは合格 0、違反 1、取得・設定・ネットワーク・グラフの誤り 2。
`--platform all` は 1 つのプラットフォームが失敗しても残りを検査し、最後に 2 で終わる。

許可一覧に項目を足すのは、キャッシュに無い構築機側の派生物を、許可した理由と
除去条件を説明できる場合に限る。`match` はハッシュと`.drv`を除いた名前を小文字にした
文字列への`re.search`の正規表現とし、`^`と`$`は項目側に書く。
原因をまだ特定していないものは`provisional: true`を付け、暫定の許可だけに当たる
派生物は警告として表示され、失敗にはならない。原因を特定したら`provisional`を外すか
項目を削除する。対象側の派生物は`target_patterns`で数え、許可一覧には入れない。
未使用の許可は出力に現れるため、不要になった項目は削除する。

`local_build_limits`は、プラットフォームごとに、手元で構築する`target`（対象側）と
`host`（構築機側）の派生物の件数の上限を持つ。無駄な手元構築が増えたことを検出するための
値であり、`own`と`small`には上限を付けない。件数が上限を超えると`件数の超過`として
表示し、終了コード1で失敗する。上限が書かれていないプラットフォームや種別は検査しない。
上限を超えたときは、原則として依存を減らす。必要な増加なら、
`docs/architecture/DEPENDENCIES.md`に根拠を書き、`docs/perf/DECISIONS.md`に理由を1行
書いてから、`nix/dependency-policy.json`の上限を上げる。依存を減らして件数が下がった
ときは、上限を新しい値に下げる。

検査の単体試験は次のコマンドで動かす。

```sh
python3 -m unittest discover -s scripts/tests -p "test_check_nix_deps.py"
```

### Ninjaの依存記録の修復

`premature end of file; recovering`とともに変更のない対象が再構築される場合は、
対象構築を停止し、依存記録を退避してNix環境のNinjaで再圧縮する。macOSの例:

```sh
cp -p build/tdd-macos/.ninja_deps build/tdd-macos/.ninja_deps.backup
cp -p build/tdd-macos/.ninja_log build/tdd-macos/.ninja_log.backup
./scripts/run-shared-test-env ninja -C build/tdd-macos -t recompact
```

対象を一度構築して不足記録を再生成し、続く構築が`ninja: no work to do.`になることを確認する。

### 設計・文書・図の保守

| 正本 | 所有する情報 |
| --- | --- |
| 本書 | 全OSの開発操作と保守手順 |
| [アーキテクチャガイド](README.md) | 現在の責務、依存方向、実行経路、ソースの調査入口 |
| [GitHub Issues](https://github.com/serika12345/librepaint/issues) | 目的、対象範囲、前提、完了条件、検証結果、残作業 |
| [GitHub Projects](https://github.com/users/serika12345/projects/2) | 作業の着手順と進行状態 |
| GitHubの子Issue・依存関係 | 作業の分割と完了を待つ条件 |
| [AGENTS.md](../../AGENTS.md) | エージェントの作業規則 |
| [資産の採用・帰属資料](../ios/non-code-assets.md)と各ソースの通知 | 配布資産の範囲とライセンス根拠 |

新しい操作手順は本書の対応する節を更新する。固定バージョン、プラグイン一覧、資産一覧は
定義ファイルを正本とし、文書からその定義へリンクする。過去の作業結果はIssueとGit履歴で参照する。

責務・所有ターゲット・許可する直接リンクを変更するときは
`docs/architecture/package-boundaries.json`とCMakeを同期する。各OSの`configure`は
CMake File APIから所有と依存方向、製品ターゲット全体の非循環性を検査する。
ソースの調査はアーキテクチャガイドの[変更内容から見る場所](README.md#変更内容から見る場所)を起点に、
呼出元、近傍CMake、プラグインJSON、試験を確認する。

D2を編集したらdocsシェルでSVGを再生成し、設計と図の対応をレビューする。

```sh
scripts/docs/render-architecture.sh
```

図の生成元は`docs/architecture/*.d2`。Markdownから参照するSVGも追跡する。

## Issueによる作業管理

Issueへの書き込みは、利用者の明示的な依頼を受け、対象と文面・変更内容の全体を提示し、
その案への承認を得てから行う。起票、コメント、本文編集、ラベル・状態変更、削除のすべてに適用する。
実装依頼や作業完了、文書の同期はIssueへの書き込み許可を兼ねない。
既存投稿の修正にも同じ手順を適用し、承認された変更だけを実行する。
本書のIssueへの記録・同期手順はすべてこの条件に従う。

ローカルの作業内容と秘密情報の運用状況は、秘密値が含まれなくても機微情報として扱う。
実際の鍵の保管・復旧方法、認証情報の設定状況、個人のパス、ホストや端末の稼働状況、
保存物や容量の詳細は会話内で扱う。非公開の保存先は利用者が指定したものを使う。
Issue、Projects、追跡文書には、一般化した手順と公開可能な製品・開発情報を置く。

作業開始時はProjectsで進行中・レビュー待ちの作業と着手順を確認し、対象Issueの本文、親子関係、
依存関係、関連PR、直近の検証結果を現在のファイルへ照合する。コマンドラインでは次を入口にする。

```sh
git status --short --branch
gh project item-list 2 --owner serika12345
gh issue list --repo serika12345/librepaint --state open
gh issue view <issue-number> --repo serika12345/librepaint --comments
```

起票前に既存Issueを検索する。同じ目的は集約し、大きい作業は有限な子Issueへ分ける。
各Issueには目的、観測する結果、範囲と所有ファイル、構造変更の移動元・移動先、
完了条件、プラットフォーム別検証、停止条件を記載する。前提は必要な成果と所有Issueを併記し、
単独で理解できる文面にする。作業の分割は子Issue、他Issueの完了待ちは依存関係へ登録する。
部分的な成果を利用できる関係や調査と本番統合の条件は、本文で区別する。

進行状態と着手順はProjectsを正本とし、Issueのopen／closedと終了理由で受入れ・中止を表す。
停止した作業はIssueへ再開条件を記録する。Milestoneは期限や完了条件を持つ成果物・リリースに使用する。
起票フォームは`.github/ISSUE_TEMPLATE/work.yml`で管理する。

検証は会話で報告し、公開用の案には挙動と検証を説明するために必要な情報だけを含める。
作業完了時は設計文書と開発手順を更新し、検証結果、残作業、次の操作を会話で報告する。
Issueへの反映は依頼と文面承認を経て行い、未反映の作業詳細は会話内で扱う。
コミット、プッシュ、マージ、ブランチ削除、成果物公開は明示的な依頼後に行う。

## 責務単位の並列実装

並列作業は一人の統合担当と最大三つの実装担当で行う。製品ヘッダー、実装、試験、CMake、
生成物の所有が重ならない範囲へ分ける。統合担当は開始前に同じ基準コミットから担当票を作り、
担当票と`preparing`、`implementing`、`ready`、`blocked`、`integrated`の状態を作業中の会話で共有する。

```text
担当識別子・基準コミット・作業ツリー絶対パス:
目的と観測する挙動:
公開ヘッダー・public API識別子・変更許可パス:
担当CMakeファイルと対象・最も近い既存契約:
対象プラットフォーム・共有コンパイラーキャッシュ:
構築実行許可: waiting | granted
Git操作権限: uncommitted | transport-commit
追加委任: forbidden | authorized
統合順・停止条件:
```

統合担当は`AGENTS.md`、アーキテクチャ文書、共有生成物を所有する。
明示的なブランチ作成権限を得て、存在しない兄弟ディレクトリーへ専用作業ツリーを作る。

```sh
task_primary_root="$(pwd -P)"
task_base_commit="$(git rev-parse HEAD)"
task_lane="<担当識別子>"
task_worktree="$(dirname "$task_primary_root")/librepaint-work-$task_lane"
test ! -e "$task_worktree"
git worktree add -b "work/$task_lane" "$task_worktree" "$task_base_commit"
```

各担当は専用Ninja木を使い、コンパイラーキャッシュだけを共有する。
主作業ツリーの評価済み環境を`run-shared-test-env`で読み込む。担当票のキャッシュ絶対パスを指定する。

```sh
task_shared_ccache="<共有コンパイラーキャッシュの絶対パス>"
LIBREPAINT_SHARED_CCACHE="$task_shared_ccache" \
  ./scripts/run-shared-test-env ./scripts/run-test <target> [ctest-regex]
```

環境自体の変更は主作業ツリーを割り当てた担当が行う。各担当は変更前の計画、直接依存、空構築範囲を
確認し、構築許可後に対象試験・反復・影響範囲・高速検査を実行する。
Linux検証はLinux担当が対象ホストで実施し、未実施条件を他OSの結果と区別する。
許可パス・公開API・依存を越える変更、他担当との重複、曖昧な挙動分類を発見したら停止する。

引渡しには次を記録する。

```text
状態: ready | blocked
基準コミット・担当先端・変更パス・移動元と移動先:
保証する挙動と分類・利用者から観測する結果と試験:
期待した最初の診断:
変更前後の計画・直接依存・コマンド数・入力数:
対象CTest・反復・影響範囲・高速検査の結果:
未実施プラットフォーム・残る危険・次の操作:
```

`transport-commit`の担当は許可パスの変更を引渡しコミットにまとめる。
`uncommitted`の担当は未コミットのまま引き渡す。統合担当は一件ずつ範囲と非重複を確認して取り込み、
設計文書と開発手順を同期し、対象CTestと高速検査を再実行する。
Issueへの反映は依頼と文面承認を経て行う。

統合と検証が済んだ担当作業ツリーは、処理終了、変更なし、ブランチによる履歴保持を確認して除去する。
`git worktree remove --force <絶対パス>`は登録済み担当パスに限定し、無視対象の専用構築木も同時に除去する。
未統合・未コミットの作業ツリーは保持する。利用中の主増分構築木・共有キャッシュ・利用者の成果物を保護し、
回収量と保持した生成物を会話で報告する。ブランチ削除は別途明示的な依頼を受けて行う。
