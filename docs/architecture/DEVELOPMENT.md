# LibrePaint開発マニュアル

この文書では、開発環境の準備、日常のコード編集とテスト、各OS向けパッケージの作成、実機への配備、保守の手順を定める。特に断りがない限りコマンドはリポジトリルートで実行する。コマンド例における`<...>`は実際の値へ置き換える引数を表し、`[...]`は省略可能な引数を表す。

| 目的 | 参照する節 |
| --- | --- |
| 初回の環境準備と日常のビルド・テストを行う | [開発環境](#開発環境)、[編集と検証](#編集と検証) |
| macOS、Linux、Windows向けのアプリを作る | [デスクトップ](#デスクトップ) |
| Android向けのAPKやAABを作り端末で検証する | [Android](#android) |
| iPhoneやiPad向けのIPAを作り実機へ配備する | [iOS／iPadOS](#iosipados) |
| 依存定義、キャッシュ、設計文書と図を更新する | [保守](#保守) |
| Issueに基づく作業管理を行う | [Issueによる作業管理](#issueによる作業管理) |
| 複数の担当者で分担して実装する | [責務単位の並列実装](#責務単位の並列実装) |

## 開発環境

Flakesを有効化したNixとdirenvを導入し、使用中のシェルでdirenvフックを有効にする。コンパイラー、CMake、Ninja、CTest、各種検査スクリプトの依存環境はすべてNixから供給される。

| ビルド対象 | 構築ホスト | `build-incremental`のプラットフォーム指定 |
| --- | --- | --- |
| macOS | macOS | `native` |
| Linux | Linux | `native` |
| Windows | x86_64 Linux | `windows` |
| Android ARM64／x86_64 | x86_64 Linux | `android`／`android-x86_64` |
| iOS／iPadOS arm64 | 固定版Xcodeを導入したApple Silicon Mac | `ios` |

初回に作業ツリーで次のコマンドを実行する。

```sh
direnv allow
```

これ以降は`.envrc`によって`test`開発シェルが読み込まれ、`scripts/`が`PATH`へ追加される。日常の開発では同じ評価済み環境と永続的なNinja構築ディレクトリーを再利用する。

```sh
build-incremental native build krita
run-test kis_strokes_queue_test
verify-quick
```

自動実行スクリプトなどdirenvの環境変数を引き継がないプロセスからは、`./scripts/run-shared-test-env`を経由して呼び出す。このラッパーでは、主作業ツリーの`.direnv/flake-profile-<ハッシュ>`のうち最も新しい評価済みプロファイルを`nix print-dev-env`で読み込む。

```sh
./scripts/run-shared-test-env ./scripts/build-incremental native build krita
./scripts/run-shared-test-env ./scripts/run-test kis_strokes_queue_test
./scripts/run-shared-test-env ./scripts/verify-quick
```

初回のプロファイル作成時や、開発シェル定義、Flake入力、`flake.lock`、ソース絞り込み規則を変更した後には`nix develop .#test`を実行して環境を再評価する。文書とアーキテクチャ図だけを編集する場合は軽量な`nix develop .#docs`を利用できる。ローカルFlakeの評価ではその時点のソースツリーがNixストアへ複製されるため、通常の編集やテストのたびに`nix develop`を実行してはならない。追加ツールが必要な場合は最小限のNixシェルへ定義するか、一時利用として`nix shell`で呼び出す。

## Nixストアの肥大化の防止

`path:`形式のFlake参照は`.gitignore`を考慮せず、ディレクトリー全体をNixストアへ丸ごと複製する。`build/`、`.cache/`、`.git/`が実体として作業ツリー内に置かれている場合は、1回の評価で数十GiBの複製が発生する。`nix eval --impure --expr`内でローカルパスを`builtins.getFlake`に渡した場合も同様である。追跡対象外の150MBファイルを含む検証用Gitリポジトリでの実測結果は次のとおりである。

- `builtins.getFlake (toString ./.)`では`build/`と`.git/`を含む143MBがストアへ複製される。
- `builtins.getFlake "path:<パス>"`でも同じく全体が複製される。
- `builtins.getFlake "git+file://<パス>"`ではGitの追跡対象ファイルだけが参照され、余分な複製は0MBとなる。
- `nix flake metadata .`などの標準CLIでもGitの追跡対象ファイルだけが参照される。

LibrePaintでは次の4層の仕組みで巨大複製の発生を防ぎ、万一漏れた複製も検知して回収する。

1. 作業ツリー直下の`build/`、`.cache/`、`logs/`、`build-ios/`はリポジトリ外の状態ディレクトリーを指すシンボリックリンクとする。`.envrc`から`scripts/ensure-state-links.py`が呼ばれ、環境変数`LIBREPAINT_STATE_ROOT`の下に`<作業ツリー名>-<実パスのハッシュ>/`が作られる。`LIBREPAINT_STATE_ROOT`の既定値は`~/.local/state/librepaint`である。
2. `PATH`の先頭に置かれるラッパー`scripts/nix-guard/nix`ですべての`nix`呼び出しを記録し、このリポジトリを指す`path:`参照、リモート参照以外を渡した`builtins.getFlake`、およびGit作業ツリーとして認識されない場所での`.#`参照を終了コード2で拒否する。direnv環境、`scripts/run-shared-test-env`、`scripts/build-incremental`、`scripts/platform/enter-incremental-environment`のすべてがこのラッパーを`PATH`先頭へ追加する。
3. `scripts/check-store-hygiene.py`で実体ディレクトリーの混入、8GiBを超える作業ツリーの見かけ上のサイズ、`/nix`ボリュームの空き容量不足を検査する。空き容量の下限はボリューム全体の15%を30〜100GiBの範囲に丸めた値であり、`--min-free-gib`で明示指定もできる。この検査は`verify`、`verify-quick`、`scripts/build-incremental`、`scripts/run-shared-test-env`が`nix`を呼び出す前に自動実行される。
4. `scripts/store-guard.py`で`/nix/store`内の`-source`で終わるパスを走査し、1GiBを超える新規パスをログへ記録し、このリポジトリの不要な複製と判定でき参照元も存在しないパスを削除する。

### Linuxでのstore-guard常駐化

systemdのユーザータイマーとして登録すると定期的に自動走査される。`scripts/systemd/librepaint-store-guard.service`内の`@REPO@`をリポジトリの主作業ツリーの絶対パスに置換して`~/.config/systemd/user/`へ配置する。追加の作業ツリーは`scripts/worktree-gc.py`で削除されるため、次のコマンドは主作業ツリーのルートで実行する。

```sh
mkdir -p ~/.config/systemd/user
sed "s|@REPO@|$PWD|g" scripts/systemd/librepaint-store-guard.service \
  > ~/.config/systemd/user/librepaint-store-guard.service
cp scripts/systemd/librepaint-store-guard.timer ~/.config/systemd/user/
systemctl --user daemon-reload
systemctl --user enable --now librepaint-store-guard.timer
loginctl enable-linger "$USER"
```

`nix`呼び出しの履歴は`$LIBREPAINT_STATE_ROOT/nix-calls.log`に記録され、巨大複製の検知・削除・空き容量警告は`$LIBREPAINT_STATE_ROOT/store-guard.log`に記録される。加えて`.envrc`の読み込み時にも、前回実行から1時間以上経過していれば`scripts/store-guard.py --if-due 3600`がバックグラウンドで起動する。

### macOSでのstore-guard常駐化

macOSではプライバシー保護機構のTCCによってバックグラウンドジョブから`~/Documents`などの保護されたフォルダーを読み取る操作が制限される。保護されたフォルダーに置いたリポジトリでlaunchdエージェントとして動かす場合は、システムのプライバシー設定から`python3`へフルディスクアクセスを付与する必要がある。付与しない環境ではdirenv読み込み時の1時間ごとのバックグラウンド実行で代替される。

launchdへ登録する際は、`scripts/launchd/dev.librepaint.store-guard.plist`内の`@REPO@`をリポジトリの絶対パスに、`@HOME@`をホームディレクトリーに置換して`~/Library/LaunchAgents/`へ配置する。

```sh
mkdir -p ~/Library/LaunchAgents "$HOME/.local/state/librepaint"
sed -e "s|@REPO@|$PWD|g" -e "s|@HOME@|$HOME|g" \
  scripts/launchd/dev.librepaint.store-guard.plist \
  > "$HOME/Library/LaunchAgents/dev.librepaint.store-guard.plist"
launchctl bootstrap gui/$(id -u) "$HOME/Library/LaunchAgents/dev.librepaint.store-guard.plist"
```

テンプレートの`StartInterval`は600秒であり、10分間隔で`scripts/store-guard.py`が実行される。標準出力と標準エラー出力は`$LIBREPAINT_STATE_ROOT/store-guard.out`へ書き出される。登録を解除するときは次のコマンドを実行する。

```sh
launchctl bootout gui/$(id -u)/dev.librepaint.store-guard
```

### Flake参照の安全な書き方

式の中で`builtins.getFlake`を使う場合はリモートFlake参照または`builtins.getFlake "git+file://$PWD"`を渡す。作業ツリーの属性値を取り出すだけであれば`nix eval .#<属性>`を使用する。

別のホストにあるリポジトリーを`git+ssh`などのリモートFlake参照で構築するときは、`rev=`でコミットを指定する。`ref=`だけを渡すと`tarball-ttl`の期間内は前に取得したコミットが評価される。

### 衛生検査で違反が出た場合の対処

- 実体の状態ディレクトリーが検出された場合：ビルドプロセスが停止している状態で`scripts/ensure-state-links.py --migrate`を実行し、既存データを外部の状態ディレクトリーへ移行する。
- `path:`参照が拒否された場合：作業ツリー内で`.#<output>`形式を使用する。Gitリポジトリとして認識されていない場合はディレクトリー所有者や`safe.directory`設定を修正し、`git rev-parse --show-toplevel`が成功する状態にする。
- `/nix`の空き容量が下限を下回った場合：`$LIBREPAINT_STATE_ROOT/store-guard.log`で漏れたソース複製を確認し、不要な古い世代をガベージコレクションで回収する。

### Nixデーモンの自動ガベージコレクション設定

NixOSまたは`nix.conf`の管理者設定において空き容量に応じたストアの自動回収を有効にしておくと枯渇を防げる。

```nix
nix.settings.min-free = "100GiB";
nix.settings.max-free = "300GiB";
```

## 外部バイナリキャッシュへ登録する前の確認

`flake.nix`および`nix/`配下の定義には、実験用のビルドフラグや一時的な検査緩和を残さない。失敗原因の切り分けには`nix build --impure --expr`上での`overrideAttrs`や`--keep-failed`を用い、追跡ファイルへは書き込まない。上流修正待ちなどの理由で暫定処理を入れる場合は除去条件をコメントに明記する。

外部バイナリキャッシュへ派生物をアップロードする前には、次の4点を満たしたFlakeでビルドし直す。

- `python3 scripts/check-flake-hygiene.py`が成功していることを確認する。このスクリプトでは`flake.nix`と`nix/**/*.nix`を走査し、`ninjaFlags`、`makeFlags`や`buildFlags`の`-k`、`NIX_DEBUG`、`enableDebugging`、`separateDebugInfo`といった診断用指定と、`EXPERIMENT`、`XXX`、`TEMP`、`DEBUG ONLY`の目印コメントを検出する。同一行または直前行に`nixpkgs`、`Issue #`、`remove when`、`drop when`、`removal`のいずれかを含む理由付きコメントがある箇所だけは許可される。
- `nix/dependency-policy.json`に原因未調査の`provisional`項目が残っていないことを確認する。Androidビルドではバイナリキャッシュ上の標準`gradle_8`である8.14.6を使用し、JDK 17は各ビルド段階の`JAVA_HOME`で指定する。
- `nixpkgs`側へPyQt6 6.12.0とmacOS向け修正が取り込まれた後は、`nix/pyqt6-overrides.nix`と関連オーバーライドを除去する。
- アップロード対象のストアパスが、上記の衛生確認を通過した後のFlake評価から生成された出力であることを確認する。

## 作業ツリーの作成と片付け

作業ツリーを増やすたびに`.direnv`がNixのGCルートを生成して依存閉包を保持し、状態ディレクトリーに構築木が作られるため、使い終わった作業ツリーを放置すると状態ディレクトリーとストア閉包が蓄積する。またリポジトリ内部に作業ツリーを作ると万一のソース複製時に二重に取り込まれる。

新しい作業ツリーは必ず`scripts/new-worktree.py`で作成する。作成先は環境変数`LIBREPAINT_WORKTREE_ROOT`配下のリポジトリ外ディレクトリーである。既定値は主作業ツリーと同じ階層のディレクトリーであり、その名前は主作業ツリーの名前の末尾に`-wt`を付けたものである。たとえば主作業ツリーが`~/src/librepaint`であれば、既定値は`~/src/librepaint-wt`である。

```sh
scripts/new-worktree.py NAME --purpose "作業の目的" --new-branch NAME
scripts/new-worktree.py NAME --purpose "作業の目的" --branch BRANCH
scripts/new-worktree.py NAME --purpose "作業の目的" --detach REF
```

`--owner`オプションに`claude`、`opencode`、`user`のいずれかを渡して作成主体を記録できる。作成された作業ツリーには`build`、`.cache`、`logs`、`build-ios`のシンボリックリンクが張られ、`$LIBREPAINT_STATE_ROOT/worktrees.json`の台帳へ名前、目的、作成主体、ブランチまたは参照、作成日時が登録される。

既存の未登録作業ツリーを移動せず台帳へ登録する場合は`--adopt`を使用する。

```sh
scripts/new-worktree.py --adopt PATH --purpose "作業の目的"
```

不要になった作業ツリーの整理には`scripts/worktree-gc.py`を使用する。引数なしで実行すると分類一覧だけを表示する。最終使用時刻から3日以内の作業ツリーおよび`git worktree lock`でロック中の作業ツリーは削除候補から保護される。最終使用時刻は最新コミット日時と状態ディレクトリー上位3階層の更新日時のうち新しい方で判定される。

```sh
scripts/worktree-gc.py
scripts/worktree-gc.py --days 14
scripts/worktree-gc.py --apply
```

各作業ツリーは次の5区分に分類される。

| 区分 | 意味 |
| --- | --- |
| `prunable` | 作業ツリーの実体ディレクトリーが既に存在しない状態である |
| `unregistered` | Gitには登録されているが`worktrees.json`の台帳に記録がない状態である |
| `inside-repo` | リポジトリのルートディレクトリー内部に配置されている違反状態である |
| `eligible` | 未コミット変更や未プッシュコミットがなく経過日数を満たした削除可能な状態である |
| `needs-review` | 未コミット変更、未プッシュコミット、直近の使用、ロック、実行中プロセスのいずれかがあり自動削除しない状態である |

`--apply`を指定すると`prunable`と`eligible`だけが処理され、作業ツリー本体、台帳エントリ、対応する状態ディレクトリーが一括で削除される。`unregistered`と`inside-repo`は自動削除されず、`scripts/check-store-hygiene.py`において`prunable`、`inside-repo`、`unregistered`がエラーとして検出され、`eligible`の残存と台帳登録4件超が警告として表示される。`scripts/store-guard.py`でも1日1回この分類を確認し、削除可能な作業ツリーがある場合はログへ記録する。自動運用用の`build/agent-loop/oc.sh`が配置されている環境では同スクリプトへのイベント通知も送られる。

`--apply`では作業ツリーの削除の後に、構築で使われなくなり最終使用から`--days`日を超えた構築状態も削除される。対象は2種類ある。1つは存在する作業ツリーのどれからもリンクされていない共有の開発プロファイルである。もう1つは存在する作業ツリーの状態ディレクトリーにあるiOS、Android、Windowsの構成ごとの構築木のうちプラットフォームごとに最後に使われた構築木を除いたものである。構築の処理がロックを保持している構築木は残される。構築木の最終使用時刻は、構築木とその直下の項目とロックファイルの更新時刻のうち最も新しいものである。ロックファイルの更新時刻は、`scripts/platform/hold-build-lock.py`でロックを取得するたびに更新される。引数なしで実行すると削除の候補が`unused-profile`と`superseded-tree`の行で表示される。

## 編集と検証

### 増分構築

日常のコード変更と検証には`build-incremental`を使用する。

```sh
build-incremental <platform> <operation> [target]
```

| 操作 | 動作 |
| --- | --- |
| `path` | 現在選択されているNinja構築ディレクトリーのパスを表示する |
| `configure` | CMake構成を同期し、パッケージ依存方向と全製品ターゲットの非循環性を検査する |
| `plan [target]` | コンパイルやリンクを実行せず、同期済みのNinjaビルド計画を表示する |
| `build [target]` | 指定ターゲットと必要な依存ターゲットの変更分だけを増分ビルドする |
| `bootstrap [target]` | 初回または大規模な構成変更後に増分ビルドの基準木を作成する |
| `cache-stats` | ネイティブ、Android、Windows向けのコンパイラーキャッシュ統計を表示する |

`configure`、`plan`、`build`、`bootstrap`では、構築木ごとの`<構築木>.lock`が`scripts/platform/hold-build-lock.py`によって排他的に確保され、スクリプトの終了まで保持される。同じ構築木への2つ目の操作は、待機中であることを表示して先の操作の終了を待つ。Ninjaには構築木の排他制御がないため、同じ構築木で2つのNinjaが走ると同じターゲットを二重に構築し、`.ninja_log`と`.ninja_deps`の更新が競合する。Androidでは`package-product`、`package-test`、`run-test`も同じ構築木を排他し、iOSでは従来どおり`<構築木>.lock`ディレクトリーで排他する。

ネイティブ環境の`configure`、`plan`、`build`、`bootstrap`を実行した場合は、リポジトリルートの`compile_commands.json`が選択中の構築ディレクトリーへ接続され、`clangd`から実際のビルドフラグを参照できるようになる。

| 対象プラットフォーム | 永続構築ディレクトリー | コンパイラーキャッシュ |
| --- | --- | --- |
| macOS／Linux | `build/tdd-macos`／`build/tdd-linux` | `$LIBREPAINT_STATE_ROOT/ccache/native` |
| iOS | `build-ios/krita/device-incremental/<構成指紋>` | `$LIBREPAINT_STATE_ROOT/ccache/ios` |
| Android ARM64／x86_64 | `build/android/<ABI>/<構成指紋>` | `$LIBREPAINT_STATE_ROOT/ccache/android`／`android-x86_64` |
| Windows | `build/windows/x86_64/<構成指紋>/ninja` | `$LIBREPAINT_STATE_ROOT/ccache/windows` |

コンパイラーキャッシュは全作業ツリーで共有する。作業ツリーの状態ディレクトリーには作業ツリーを指すシンボリックリンク`source`が置かれ、増分構築ではCMakeのソースディレクトリーにこのリンクを、構築ディレクトリーに状態ディレクトリー内の実パスを渡す。`CCACHE_BASEDIR`は状態ルートであり、ccacheではコンパイラーの引数の絶対パスが構築ディレクトリーからの相対パスに書き換えられる。構築ディレクトリーから`source`までの相対パスはどの作業ツリーでも同じため、ある作業ツリーでコンパイルした結果が別の作業ツリーで再利用される。これらの値は`scripts/ensure-state-links.py --print-environment <プラットフォーム>`で求められ、開発シェルと各構築スクリプトで同じ値が設定される。テストのデータと出力先の絶対パスは、ターゲットごとに生成される`<ターゲット>_test_paths.cpp`と`kritatestsdk_paths.cpp`に書かれる。テストのソースでは`FILES_DATA_DIR`などのマクロが`sdk/tests/KisTestPaths.h`で宣言された記号名に展開されるため、テストのコンパイル結果も作業ツリーをまたいで再利用される。`AOSP_MODEL_PATH`などの絶対パスをマクロで受け取る一部のテストは、作業ツリーごとにコンパイルされる。共有の置き場を作るときには、ネイティブでは40GB、そのほかでは20GBの上限が`ccache.conf`へ書き込まれる。既にある`ccache.conf`の上限はそのまま使われ、`ccache -M`で変更できる。Androidの増分構築では、Gradleのユーザーホーム、Androidのツールのユーザーホーム、試験用のAPKに署名する鍵も`$LIBREPAINT_STATE_ROOT/android/`の下に置かれ、全作業ツリーで共有される。Gradleとそのツールではユーザーホームがロックで守られるため、複数の作業ツリーから同時に構築できる。

iOS、Android、Windowsでは、Nix式が読むリポジトリー内のファイルのハッシュごとに開発プロファイルを`$LIBREPAINT_STATE_ROOT/nix-profiles/<プラットフォーム>/<入力指紋>/`へ固定し、全作業ツリーで共有する。対象のファイルは`flake.nix`と`flake.lock`から相対パスをたどって`scripts/platform/nix-input-files.py`で列挙され、direnvでも同じファイルが監視される。入力指紋は開発シェルの名前と、各ファイルの作業ツリーからの相対パスと内容のハッシュから求められる。このため、入力が同じ作業ツリーでは`nix develop`の評価なしに既存のプロファイルが使われる。プロファイルの作成中は`<入力指紋>.lock`が排他ロックされ、同じプロファイルを求める別のプロセスは作成の完了を待つ。プロファイルを使うたびにプロファイルの`last-use`が更新され、作業ツリーの状態ディレクトリーの`nix-profiles/<プラットフォーム>`から使用中のプロファイルへリンクが張られる。現在の入力に対応するプロファイルのパスは`scripts/platform/incremental-profile.py <プラットフォーム> <開発シェル>`で表示され、プロファイルがまだ作られていなければ作成される。製品ソースの編集では同じプロファイル、Ninja構築木、ccacheが再利用され、依存定義を変更したときだけ新しい構成指紋の構築木へ切り替わる。切り替え前の構築木とプロファイルは`scripts/worktree-gc.py --apply`で削除される。各プラットフォームの構成では毎回`--fresh`でCMakeのキャッシュを作り直し、現在の環境で見つかるパッケージのパスだけを記録する。プラットフォームの開発シェルに入る際は、作業ツリーの開発シェルが設定した`CMAKE_PREFIX_PATH`などの探索パスが外される。

#### 増分構築したアプリの起動

`krita/main.cc`では、実行ファイルのディレクトリーかその上の階層に`CMakeCache.txt`があると構築木の中と判定し、`qFatal`で起動を拒否する。このため、`build/tdd-linux/bin/LibrePaint`を直接実行することはできない。増分ビルド後に構築木の外の任意の展開先ディレクトリーへ`cmake --install`で配置してから起動する。この展開は数秒で完了する。

```sh
direnv exec . cmake --install build/tdd-linux --prefix <展開先>
direnv exec . env LD_LIBRARY_PATH=<展開先>/lib <展開先>/bin/LibrePaint
```

展開されたバイナリーにはRPATHが付与されないため、`LD_LIBRARY_PATH`で`<展開先>/lib`を指定し、Qtなどの外部ライブラリーは開発シェルの環境変数から解決する。後述の性能計測や画面確認スクリプトから増分ビルド版を起動する場合は、開発シェルの環境変数を読み込んだ後に`HOME`、`XDG_*`、`DISPLAY`を実行時の値へ戻して`<展開先>/bin/LibrePaint`を呼び出す小さな起動ラッパースクリプトを用意して渡す。フルビルドを行う`nix build .#librepaint-linux`は本体全体を再コンパイルして1時間以上を要するため、依存定義や配布パッケージ構成を検証するときにだけ使用する。

macOSでは`scripts/platform/install-macos-incremental`を実行した場合は、増分構築木からそのまま起動可能な`LibrePaint.app`バンドルが組み立てられる。G'MIC、Python、MLT、FFmpeg、Qtプラグインのパスを解決するランチャーは`nix/macos/bundle-tools.nix`で生成され、配布用の`nix build .#librepaint-macos`とも同じツールを共有している。ランチャーのパスは開発シェルの環境変数`LIBREPAINT_MACOS_BUNDLE_TOOLS`から渡される。

```sh
build-incremental native build
scripts/platform/install-macos-incremental
open build/macos-app/LibrePaint/bin/LibrePaint.app
```

初回のみG'MICのビルドに約2分かかるが、2回目以降のバンドル組み立ては約10秒で完了する。出力先は実行のたびに再作成され、`--prefix`で任意の場所へ変更できる。開発機での起動にはアドホック署名が使われ、配布用の署名は`macos-deploy.py`で行う。なお`krita`ターゲットはQMLモジュールの`kritaqmlcomponents`を依存に含むため、`build-incremental native build krita`を展開するとQML部品もあわせて配置される。

### 開発版とリリース版の同居

開発版とリリース版では同じプログラムが動作し、起動時に`KritaVersionWrapper::isDevelopersBuild()`でパッケージから版が判定される。macOSとiPadOSではバンドル識別子、Androidではパッケージ名に末尾が`dev`の構成要素があると開発版と判定される。LinuxとWindowsでは、プログラムのディレクトリーの隣に`share/librepaint/development-channel`があると開発版と判定される。CMakeオプション`LIBREPAINT_CHANNEL`では、識別子、表示名、この目印のファイルといったパッケージのデータだけが切り替わる。既定値は`dev`であり、増分構築やCMakeプリセットでは開発版が生成され、Nixの配布パッケージ出力では`-DLIBREPAINT_CHANNEL:STRING=release`によりリリース版が生成される。構築木にも目印のファイルが置かれるため、構築木から実行するテストは開発版として動作する。開発版とリリース版は同一端末へ同時に導入でき、設定ファイル、リソース保存先、多重起動防止キーが分離されているため並行して起動できる。

| OS | リリース版 | 開発版 |
| --- | --- | --- |
| Linux | 設定は`~/.config/librepaintrc`、リソースは`~/.local/share/librepaint`、デスクトップエントリ名は`io.github.serika12345.librepaint`である | 設定は`~/.config/librepaint-dev`、リソースとログは`~/.local/share/librepaint-dev`、デスクトップエントリ名は`io.github.serika12345.librepaint.dev`である |
| macOS | バンドル識別子は`local.librepaint.macos`、表示名は`LibrePaint`である | バンドル識別子は`local.librepaint.macos.dev`、表示名は`LibrePaint Dev`であり、設定とリソースのパスにはLinuxと同じ`-dev`接尾辞が付く |
| Windows | 設定は`%LOCALAPPDATA%\librepaintrc`、リソースは`%APPDATA%\librepaint`である | 設定は`%LOCALAPPDATA%\librepaint-dev`、リソースは`%APPDATA%\librepaint-dev`である |
| Android | アプリ識別子は`io.github.serika12345.librepaint`、表示名は`LibrePaint`である | アプリ識別子は`io.github.serika12345.librepaint.dev`、表示名は`LibrePaint Dev`である |
| iPadOS | バンドル識別子は`local.librepaint.ipad`、表示名は`LibrePaint`である | バンドル識別子は`local.librepaint.ipad.dev`、表示名は`LibrePaint Dev`である |

コード内でユーザー別の設定やデータパスを取得する際は必ず`KisBuildChannel`を経由し、書き込み先には`appDataLocation()`などを、既存ファイルの探索には`locate()`および`locateAll()`を使用する。`QStandardPaths`を直接呼ぶと開発版からリリース版のファイルを参照してしまうため避ける。AndroidとiPadOSではOSのサンドボックスがアプリ識別子ごとに保存領域を分離する。

Android開発版のAPKは`scripts/platform/android-dev-keystore`が状態ディレクトリー内に生成・保持する開発用鍵で署名されるため、端末データを維持したまま上書きインストールできる。`scripts/perf/android-predict/check.sh`や`latency.sh`は開発版のアプリ識別子を対象とし、端末上のリリース版には影響しない。iPadOSの開発版を`scripts/perf/ipad-pen/install-dev.sh`で導入した場合は、開発用プロビジョニングプロファイルの識別子へ書き換わる。

設定ファイル名とリソースディレクトリー名は、LibrePaint 1.0.3までの`kritarc`、`kritadisplayrc`、`kritashortcutsrc`、`kritapykritarc`および`krita`から、`librepaintrc`、`librepaintdisplayrc`、`librepaintshortcutsrc`、`librepaintpykritarc`および`librepaint`へ変更されている。起動直後に`KisBuildChannel::migrateLegacyLocations()`が実行され、新しい保存先が未作成の場合に限り1.0.3の設定とリソースを引き継ぐ。デスクトップ環境では同じマシンに導入されたKrita本体の設定を消さないよう複写で引き継ぎ、AndroidとiPadOSではアプリ専用領域内のため移動で引き継ぐ。リソース保存先の設定値が1.0.3の既定パスを指していた場合は新しいパスへ更新され、自動保存の復旧探索では旧接頭辞`krita-`と新接頭辞`librepaint-`の双方を対象とする。

リリース版の設定を手動で開発版へ複製して検証する場合は、開発版の初回起動前にファイルをコピーする。Linuxでの手順は次のとおりである。

```sh
mkdir -p ~/.config/librepaint-dev
cp ~/.config/librepaintrc ~/.config/librepaintdisplayrc ~/.config/librepaintshortcutsrc ~/.config/librepaint-dev/
cp -a ~/.local/share/librepaint ~/.local/share/librepaint-dev
```

### 実装前の構築範囲監査

変更に着手する前に対象モジュール、呼び出し元、既存テスト、`CMakeLists.txt`、関連Issueを読み、守るべき振る舞いを明確にする。コード編集前のクリーンな増分ビルド計画と直接依存を確認し、テストターゲットを新設または拡張する際はクリーンビルド時の必要コマンド数を近傍の契約テストと比較する。

```sh
build-incremental native plan <target>
ninja -C "$(build-incremental native path)" -t commands <target> | wc -l
```

CMake定義とFile APIの応答から、テストが検証対象の具体的なモジュールだけにリンクしていることを確認する。アプリ全体、全プラグイン、`all`、無関係なUIライブラリーを巻き込む依存がある場合は、機能変更の前にオブジェクトターゲットの分離を行ってビルド範囲を縮小する。広範囲のリンクが不可欠な場合は、直接依存、コマンド数、縮小に必要なモジュール分割案を作業記録に整理する。

公開ヘッダーを変更する際は、同期済みの構築木を使って変更の波及範囲を測定できる。

```sh
./scripts/architecture/measure_change_impact.py \
  "$(build-incremental native path)" libs/global/KoID.h \
  --platform macos --owner-target kritaglobal --contract-target KoIDContractTest
```

このスクリプトでは直接インクルード数、推移的コンパイル工程数、翻訳単位数、直接リンク先、再リンク数、クリーンビルド工程数を同一条件で比較できる。JSON出力には`--json`を使い、ビルド時間とキャッシュヒット率の確認には`time`と`build-incremental native cache-stats`を併用する。

### テスト駆動開発と契約テスト

1. 操作主体、入力操作、観測する出力、失敗時に利用者から見える不具合を定義する。
2. 最小の振る舞い契約テストを追加し、変更前に期待どおり失敗することを確認する。
3. 契約を満たす最小の製品コード変更を実装する。
4. テストを通したまま責務境界、依存方向、オブジェクトの生存期間、公開APIを整える。
5. 影響範囲のCTestと該当プラットフォームの境界検査を実行する。

既存のテストについては呼び出し元が必要とする保証を維持する。型や関数シグネチャの形状だけを検査するテストは、ソース互換性やABI互換性の根拠を確認した上で対象と利用者を明記して保守する。画像出力を比較するテストではキャンバス寸法、色空間、ブラシプリセット、入力点列、乱数種、スレッド数、比較許容誤差、基準画像の出典を固定し、結果を維持契約、既知の端数誤差、未確定事項に分類して管理する。

### `.procreate`読み込みの検証

`KisProcreateImportContractTest`ではテスト内で合成した`.procreate`アーカイブの読み込みを自動検証している。実ファイルで検証する場合は環境変数`LIBREPAINT_PROCREATE_SAMPLE`へ対象ファイルのパスを渡して`testImportSampleFile`を実行する。レイヤーツリーが標準出力へ表示され、統合画像が`<ファイル>.png`へ書き出されるため、アーカイブ内の`QuickLook/Thumbnail.png`と見比べて色や合成結果を確認する。埋め込みICCプロファイルの変換を有効にするため、事前に`kritalcmsengine`もビルドしておく。

```sh
build-incremental native build kritalcmsengine
build-incremental native build KisProcreateImportContractTest
LIBREPAINT_PROCREATE_SAMPLE=<ファイル> QT_QPA_PLATFORM=offscreen \
  "$(build-incremental native path)/bin/KisProcreateImportContractTest" testImportSampleFile
```

### `.clip`読み込みの検証

`KisClipImportContractTest`では`plugins/impex/clip/tests/data/emptyimage.clip`をベースに画素とレイヤー構成を書き込んだテストデータでCLIP STUDIO PAINT形式の読み込みを自動検証している。実ファイルで検証する場合は環境変数`LIBREPAINT_CLIP_SAMPLE`へパスを渡して`testImportSampleFile`を実行する。実行時にはキャンバス寸法、種別ごとのレイヤー数、統合画像とファイル内プレビュー画像の画素差が出力される。実ファイルの内容保護のためレイヤー名の出力やPNG書き出しは行わない。

`.clip`プラグインのビルドにはSQLiteが必要である。Linux、macOS、Windowsでは`nixpkgs`の`sqlite`を使い、Androidでは`nix/sqlite-amalgamation.nix`から構築する静的ライブラリーを使い、iPadOSではOS標準の`libsqlite3`を使う。配布用ビルドでSQLiteが検出されない場合はCMake構成段階でエラーとし、それ以外の開発ビルドでは警告を出してプラグインを除外する。

```sh
build-incremental native build KisClipImportContractTest
LIBREPAINT_CLIP_SAMPLE=<ファイル> QT_QPA_PLATFORM=offscreen \
  "$(build-incremental native path)/bin/KisClipImportContractTest" testImportSampleFile
```

### 検証階層

変更の種類に応じて次の範囲の検証を実行する。

| 変更対象 | 実行する検証 |
| --- | --- |
| 設計文書・マニュアル | 参照リンクと実装との整合を確認し、`.d2`図を変更した場合はSVGを再生成する |
| パッケージ境界方針や検査スクリプト | `verify-quick`を実行する |
| ビルド・配布スクリプト | 変更した操作の実行と生成物の監査スクリプトを実行する |
| 単一責務の振る舞い変更 | `run-test <target> [ctest-regex]`、影響範囲のCTest、`verify-quick`を実行する |
| 複数パッケージにまたがる共有境界の変更 | `verify`を実行する |
| CMake構成の変更 | 対応プラットフォームの`build-incremental <platform> configure`と対象ビルド・テストを実行する |
| Nix式、開発環境、依存、ソース絞り込みの変更 | `nix flake check --no-build --all-systems`、`scripts/check-rebuild-scope.py`、変更派生物のビルドを実行する |
| 入力、描画、OS統合境界の変更 | 実機または対象環境での入力・保存・復帰確認、画像契約テスト、性能計測を実行する |
| リリース配布定義の変更 | 名前付き`nix build`出力の生成、成果物監査スクリプト、対象OSでの起動と主要操作の確認を行う |

`verify-quick`ではストア衛生検査、`scripts/verify-policy`の検査、ビルド入力と構成の整合検査を一括実行する。`verify-policy`ではFlake衛生検査、`scripts/tests/`のPython単体テスト群、パッケージ境界検査、公開ヘッダーおよびプラグイン登録契約検査、テスト分離検査、Nixファイルの書式検査を実行する。書式検査ではFlakeの`formatter`と同じ`nixfmt`が使われるので、`nix fmt`で整形したファイルが通る。これらの検査で読むのはリポジトリーの内容だけなので、Flakeの`checks.<system>.governance`ではNixの構築の隔離環境で`verify-policy`を実行する。ストア衛生検査と整合検査では、ホストの`/nix`と増分構築の構築木を読む。

`run-test`の第1引数にはCMakeターゲット名を渡し、省略可能な第2引数にはCTest名の正規表現を渡す。宣言済みの依存ターゲットだけがビルドされ、同じ構築木の`bin/`から製品プラグインが読み込まれる。実行時に動的ロードされるプラグインを必要とするテストでは、該当プラグインモジュールをテストのCMake依存へ明記する。

```sh
run-test kis_strokes_queue_test '^libs-image-kis_strokes_queue_test$'
ctest --test-dir "$(build-incremental native path)" \
  --output-on-failure -R '<影響範囲の正規表現>'
```

`verify`では`verify-quick`に加えてネイティブ全ターゲットのビルドと通常のCTestスイート全体を実行する。macOSでは`tdd-macos`、Linuxでは`tdd-linux`のCMakeプリセットが使用され、いずれも`BUILD_TESTING=ON`、`KRITA_ENABLE_BROKEN_TESTS=OFF`、`LIMIT_LONG_TESTS=ON`が有効になる。テストでは環境変数`KRITA_CRASH_ON_SAFE_ASSERTS=1`が設定され、安全な表明の失敗でテストが終了する。この環境変数はCTestのプリセットと、テストごとに生成されるソースの両方で設定されるため、テストの実行ファイルを直接起動した場合にも有効になる。製品の構成のフラグは、Nix式の`productCmakeFlags`から開発シェルの`LIBREPAINT_NATIVE_CMAKE_FLAGS_FILE`を経由して`build-incremental native`の構成に渡される。全ターゲットのビルドの後には`check-build-configuration.py --require <OS>`でネイティブの構築木の構成がNixの記録と照合される。不安定なテストを隔離する場合は再現条件と復帰条件をIssue #108に記録し、原因修正後に1件ずつ通常スイートへ戻す。

ビルドとテストの並列数はホストの論理プロセッサー数から自動決定される。メモリー容量の制約で並列数を抑える場合は`CMAKE_BUILD_PARALLEL_LEVEL`と`CTEST_PARALLEL_LEVEL`を指定して実行する。

```sh
CMAKE_BUILD_PARALLEL_LEVEL=4 CTEST_PARALLEL_LEVEL=4 ./scripts/verify
```

### 性能計測

描画性能の主指標は実機におけるペン入力から画面表示までの遅延時間の中央値およびP95であり、[`docs/perf/CHARTER.md`](../perf/CHARTER.md)の定めに従ってホバー中のブラシ輪郭と接触描画中のインクを分けて計測する。性能改善の合否はすべて以下の自動計測から得た数値で判定し、ハイスピードカメラ撮影は最終的な体感確認にのみ用いる。

計測では既定軌跡の合成ペン入力を再生しながら画面フレームを取り込み、各フレームに写った輪郭中心およびインク先端が何ミリ秒前の入力座標に対応するかを逆算する。軌跡両端の静止区間を用いてポインター座標と描画位置の定常オフセットを較正する。計測ツール群は`scripts/perf/pen-latency/`に配置している。

#### 計測ツール群の構成

| ファイル | 役割 |
| --- | --- |
| `trajectory.py` | 全OS共通の試験軌跡であるホバー往復と左から右への描線、およびキャンバス相対の再生計画を生成する。`speed_profiles`により1本の線の中で移動速度を段階的に変化させられる |
| `windows_capture.cpp` | Windows向けツールであり、`PT_PEN`の合成ペン入力注入とDXGI Desktop Duplicationによる画面取り込みを`QueryPerformanceCounter`基準で実行する |
| `mutter_capture.py` | Linux GNOME向けツールであり、MutterのRemoteDesktopとPipeWire経由のScreenCastを`CLOCK_MONOTONIC`基準で扱う。初回フレームでキャンバス領域を検出し、別セッションで描線帯を含む部分領域だけをリニアDMA-BUFかつ`max-framerate=0/1`で購読し、描画後アイドル時の転送とすることでMutterの合成締め切りへの干渉を避ける。フレーム表示時刻は`pipewiresrc`ログから得たPipeWireバッファ時刻直後の`DRM_IOCTL_WAIT_VBLANK`垂直同期時刻とする。診断用の`--stream monitor`は全画面転送によりMutterの締め切りを2〜4ms早め、`--memory memfd`はメインスレッドでのGPU読み戻し待機を生じさせるため通常計測では使わない |
| `macos_capture.mm` | macOS向けツールであり、Quartzイベント注入とScreenCaptureKitによる対象ウィンドウ取り込みを`mach_absolute_time`基準で実行する |
| `capture_analyze.py` | 取り込み結果から入力〜表示遅延、回ごとの中央値とばらつき、速度帯別の遅延、速度急変直後の遅延、ペン先と線の端の距離`l2p.*`を算出する |
| `analyze.py` | WindowsのPresentMon記録とアプリ内の時刻ログ`LIBREPAINT_LATENCY_LOG`を突き合わせ、パイプライン区間別の内訳、ストロークキュー待機時間、GPUオブジェクト統計を集計する |
| `presentmon_command.py` | WindowsのPresentMon起動引数とETWセッション名を組み立てるモジュールであり、非Windows環境でも単体テストで契約を検証できる |
| `surface_state.ps1` | Windows計測機の熱ゾーン温度、`% Processor Performance`、全体CPU使用率、CPU上位5プロセス、バッテリー・AC電源状態を採取する。既定の`light`モードでは計測中は5秒間隔の`Get-Counter`でCPU指標2種のみを採り、温度と上位プロセスは計測前後だけ採取して計測負荷を抑える。`on`では毎秒WMIから全項目を採取し、`off`では採取を止める |
| `thread_cpu.ps1`／`thread_cpu.py` | `hosts.json`で`thread_cpu`を`on`にした回では、500ms間隔でプロセスと各スレッドのCPU時間を`threads.csv`へ記録し、入力区間内のGUIスレッド・描画スレッド別のCPU消費秒数と待機理由を集計する |
| `power.ps1`／`power.py` | `hosts.json`で`power`を`on`にした回では、1秒間隔で`Win32_Battery`と`root\wmi`の`BatteryStatus`を`power.csv`へ記録し、入力区間の平均放電電力mWと消費電力量mWhを算出する。AC電源接続が検出された回は`power_ac=1`として電力集計から除外する |
| `presentation_check.py` | 表示完了時刻を記録する参照アプリのログと画面取り込み時刻を突き合わせ、取り込み時刻のオフセットを検証する |
| `presentation_inject.py` | 画面取り込みを使わずWaylandの`wp_presentation`通知から表示遅延を測るツールであり、録画と表示が別経路になるKWin環境などで用いる。`/dev/uinput`の仮想ペンタブレットで入力を注入し、`--librepaint`指定時は空のホームと白キャンバスでLibrePaintを起動して`probe.csv`の`present_*`行から表示時刻を集計する |
| 参照アプリ群 | 入力受信直後に最小経路で描画する基準アプリであり、Windows用の`PenProbe.cs`、Linux用の`reference_app.py`および`wayland_reference_app.c`、macOS用の`macos_reference_app.m`および`macos_metal_reference_app.m`を備える |
| トレース用共有ライブラリー | 本体コードを変更せずにバッファー交換やスタックを採取するLinux用の`gl_swap_trace.c`および`stack_sampler.c`、macOS用の`macos_gl_trace.m`を備える |

画面取り込み時刻と実際のディスプレイ表示時刻の一致性は各OSで次のとおり検証済みであり、オフセット補正なしでそのまま表示時刻として扱う。

| OS | 検証方法 | 実測差 | `capture_offset_ms`の設定 |
| --- | --- | --- | --- |
| Windows | 同一実行回のPresentMon表示時刻との比較 | 中央値差2ms以内、取り込み中も表示モード変化なし | 補正なしの0とする |
| Linux GNOME | `scripts/perf/wgpu-embed`の`wp_presentation`通知と`presentation_check.py`による比較 | 部分領域ストリームのVBlank時刻が表示時刻と一致 | 補正なしの0とする。0以外を指定すると`run.py`の実行がエラーで停止する |
| macOS | `macos_metal_reference_app.m`の`presentedTime`との比較 | +0.5ms | 補正なしの0とする |

#### Windows計測機の準備と実行制御

Windows計測機では対話デスクトップセッション上でアプリを起動するため、`setup-surface.ps1`でスケジュールタスクを初回に1度登録し、`run-remote.sh`が参照する`~/pen-latency/PresentMon.exe`へPresentMon 2.xを配置する。ETWセッション数の上限約64に達して残留セッションで計測が失敗するのを防ぐため、PresentMonのセッション名は固定の`LibrePaintPenLatency`とし、各回の前後に`logman`で明示的に停止する。`meta.txt`には終了コード、停止前の途中終了フラグ`presentmon_exited_before_stop`、開始・停止時刻、タイマー分解能、最前面ウィンドウ、プロセス優先度とCPUアフィニティーを記録する。PresentMonの記録区間が合成入力期間の95%未満だった回は`PresentMon=partial`として区間内訳の比較から除外する。

また各回の起動前には、熱スロットリングによる計測値の崩れを防ぐため`surface_state_wait`が既定で有効になっており、別プロセスの`powershell.exe`から`Win32_PerfFormattedData_Counters_ProcessorInformation`の`% Processor Performance`が2回連続で75%以上になるまで5秒間隔・最大120秒待機する。WMI呼び出しの応答停止に備えて親プロセス側でも135秒の実時間上限で強制終了させる。計測中に`% Processor Performance`が70%を下回った回や、AC電源が外れていた回は`run.py`で自動除外され、除外件数が集計表へ出力される。AC電源の切断が2回連続した場合は終了コード6で計測全体を停止する。

バッテリー駆動時の消費電力を比較する場合は次の手順で実施する。

1. Windows計測機からAC電源を外し、バッテリー残量100%前後から開始する。残量が80%を下回った時点で計測を打ち切って記録する。
2. 画面輝度、解像度とリフレッシュレート、常駐アプリ、`kritarc`を固定し、`surface_state_wait`による75%以上の回復待機を有効にする。
3. 比較する2対象の`hosts.json`エントリに`"power": "on"`と`"before"`を設定し、同一セッション内で交互に各5回計測する。
4. 回ごとの平均放電電力`rate_mw`の対差について95%信頼区間を算出し、区間が0をまたぐ場合は各10回まで追加する。Windows標準のSRUM統計`powercfg /srumutil`は集計粒度が分〜時間単位で33秒の入力区間を切り出せないため使用しない。

#### 表示経路と描画制御の切り替え用環境変数

同一バイナリー上で表示経路やイベント処理の仮説を比較するため、`libs/global/KisL1Switches.h`およびフレームペーサーに次の環境変数スイッチを用意している。未設定時はすべて各プラットフォームの標準動作となる。`hosts.json`の`env`フィールドに指定すると`run.py`経由でアプリ起動時に渡され、`meta.txt`へ記録される。

| 環境変数 | 受け付ける値 | 動作と除去条件 |
| --- | --- | --- |
| `LIBREPAINT_L1_SWAP_INTERVAL` | `0`または`1` | OpenGLサーフェスの垂直同期間隔を上書きする |
| `LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION` | `1` | 10ms単位の移動イベント間引きをバイパスして即時配送する |
| `LIBREPAINT_L1_OPENGL_RENDERER` | `desktop`、`angle`、`auto` | `kritarc`の`OpenGLRenderer`設定を一時的に上書きする |
| `LIBREPAINT_FRAME_PACING` | `0`／`off`または`1`／`on` | Windowsで`DwmGetCompositionTimingInfo`から表示周期と次回の垂直同期時刻を読み、予測描画時間と余裕時間だけ手前のタイミングで1周期1回キャンバスの描画とストローク更新引き出しを行う。`0`で要求ごとの即時更新へ戻す |
| `LIBREPAINT_FRAME_PACING_MARGIN_US` | `0`〜`16000` | フレームペーサーが描画完了見込み時刻と垂直同期の間に空ける余裕時間をマイクロ秒で上書きする。既定値は`1000`である |
| `LIBREPAINT_FRAME_PACING_TEST_PERIOD_US` | 正の整数 | 表示周期APIを持たないOS上で単調時計ベースの擬似垂直同期周期をマイクロ秒単位で生成し、メモリー検査ツール下でペーサーを検証する。LinuxとmacOSで実表示周期の取得に対応した時点で除去する |
| `LIBREPAINT_CANVAS_CHILD_WINDOW` | `0`または`1` | OpenGLキャンバスを`QOpenGLWidget`から`KisOpenGLChildWindowCanvas`と`KisCanvasSurfaceWindow`によるネイティブ子ウィンドウへの直接描画に切り替える。Android、Linux Wayland、Windowsでは`1`が既定であり、`0`で`QOpenGLWidget`経路へ戻す。Androidでは同時に`QT_ANDROID_SURFACE_CONTAINER_TYPE=0`を設定し、`TextureView`に代えて`SurfaceView`を使用する。全対象OSで子ウィンドウ経路への移行が完了した時点で除去する |
| `LIBREPAINT_ANDROID_FRONT_BUFFER` | `0`、`1`、未設定 | Androidの子ウィンドウキャンバスにおいて、ブラシ描線の接触中だけEGLサーフェスを単一バッファーへ切り替えてフレームペーサーを待たず即時転送し、ペン離脱時に背面バッファー方式へ戻す。未設定または`1`で有効となり、切り替えに失敗した端末では通常の交換経路を維持する |
| `LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE` | `1` | Androidの前面バッファー描画時に`PixelCopy`と`glReadPixels`で描線画素の欠損や背面復帰前後の差分画素数を検証し、`android_front_buffer_diff_pixels`へ記録する診断スイッチである |

`hosts.json`の各対象には`env`とは別に`kritarc`オブジェクトを指定でき、`KisConfig`が参照するファイル先頭の空グループへキーを一時書き込みして比較できる。Windowsでは計測前のファイルを`kritarc-before.txt`へ退避して終了後に必ず復元する。予測線は通常起動では全環境で既定有効だが、主指標は確定線自体の遅延を測るため、`kritarc`に`useStrokePrediction`が明示されていない対象には`run.py`によって自動的に`useStrokePrediction=false`が書き込まれる。

#### 時刻ログ`probe.csv`の主な計測印

`LIBREPAINT_LATENCY_LOG`にファイルパスを指定して起動すると、パイプライン各段階の通過時刻と状態ビットが`probe.csv`へ書き出される。WindowsのGUIサブシステムでは標準エラーがコンソールへ出ないため、この変数がある起動では自動的に`QT_FORCE_STDERR_LOGGING=1`を有効化して`app.err`へログを保存する。

- GPUコンテキストとリソース：`gl_make_current`、`gl_done_current`、`paintgl_begin`、`canvas_about_to_compose`、`gpu_texture_*`、`gpu_buffer_*`、`gpu_fbo_recreate`、`gpu_sync_*`、`color_selector_*`を記録し、`analyze.py`の`gpu_objects`行にフレームあたりの呼び出し回数と生成・破棄数を出力する。
- レンダラー選択と初回フレーム検査：`selectSurfaceConfig()`の結果を`l1_renderer_selection`、スキップされた候補を`l1_renderer_skipped`、8×8オフスクリーン描画による起動検査結果を`l1_first_frame_check`に記録し、`analyze.py`の`renderer_selection`行に集約する。
- フレームペーサー：`pacer_arm`、`pacer_pull`、`pacer_pull_lead`、`pacer_pull_late`、`pacer_issue`、`dwm_timing`を記録し、タイマー起床遅延がイベントループ待機由来かGUIスレッドビジー由来かを`extra`ビットで切り分ける。
- キャンバス更新とフォーカス経路：ブラシ輪郭要求から描画イベント到着までを`outline_request`、`outline_state`、`canvas_outline_doc`、`canvas_outline_wdg`、`canvas_update_dispatch`、`canvas_update_issued`、`canvas_widget_update_request`、`canvas_paint_event`、`canvas_initialize_gl`、`canvas_resize_gl`で追跡し、フォーカスとツール受理状態を`qt_event`、`outline_gate`、`tool_action`、`stroke_begin`で追跡する。またブラシスタンプのキュー投入時刻`stroke_paint`と書き込み完了時刻`stroke_dab`の対からワーカースレッド待機時間を算出する。

#### キャンバス表示画素の正確性検査

Windowsにおける表示経路変更時に色や拡大補間が崩れていないことを確認するため、テストパターン画像`build/perf/l2-display-check.png`を100%および400%表示でキャプチャして元画像と照合する`display_check.py`を用意している。

```sh
CAPTURE_TOOL=/path/to/windows_capture.exe \
TARGET_DISPLAY_CHECK='{"image":"C:\\path\\to\\l2-display-check.png"}' \
  scripts/perf/pen-latency/run-remote.sh <Windowsホスト> LibrePaint 1 '<LibrePaint.exeのパス>' <出力先>
scripts/perf/pen-latency/display_check.py <出力先>/<実行回ディレクトリー> --image build/perf/l2-display-check.png
```

`run-surface.ps1`でウィンドウを最大化し、`Ctrl+0`で100%、`Ctrl+=`の4回入力で400%に拡大してそれぞれ画面を取り込む。`display_check.py`ではカラーバー、グレースケール階段、1px格子の領域を検出して切り出し、色とグレーの誤差が8ビット値で8階調以下であること、1px線のコントラストが128以上で線幅が0.5〜2.5倍に保たれていること、色境界の遷移幅が`max(2, 倍率×1.5)`px以下であることを検査する。100%と400%の双方が基準を満たしたときだけ終了コード0を返す。

#### 単体ホストでの計測コマンドと較正検査

各OS単体で計測スクリプトを直接呼び出す場合は次のコマンドを使用する。

```sh
# Windows計測機の初回セットアップ（管理者PowerShellで1回実行）
powershell -NoProfile -ExecutionPolicy Bypass -File setup-surface.ps1

# Linux開発機からWindows計測機を測る場合
CAPTURE_TOOL=/path/to/windows_capture.exe \
  scripts/perf/pen-latency/run-remote.sh <Windowsホスト> LibrePaint 5 '<LibrePaint.exeのパス>' <出力先>

# Linuxデスクトップセッション上で測る場合
scripts/perf/pen-latency/run-linux.sh <ラベル> 5 <作業ディレクトリー> <出力先> -- <アプリの起動コマンド>

# macOS上で測る場合（画面収録とアクセシビリティ権限を端末アプリへ付与して実行）
MACOS_CAPTURE=/path/to/macos_capture \
  scripts/perf/pen-latency/run-macos.sh <ラベル> 5 <作業ディレクトリー> <出力先> -- <アプリの起動コマンド>

# 取り込み結果の集計
scripts/perf/pen-latency/capture_analyze.py <出力先>/<ラベル>-*
scripts/perf/pen-latency/analyze.py <出力先>/<ラベル>-*
```

取り込み画像からインク先端を検出する際、黒いブラシ輪郭線が描線の先頭より前に写り込むと遅延が実際より短く算出される。これを除外するため、1列あたりの濃色画素数の閾値`capture_dense`としてブラシ直径が画面上で占める高さの約4分の3を指定する。標準計測ブラシでの値はmacOSが`18`、Linuxが`12`、Windowsの環境変数`LIBREPAINT_CAPTURE_DENSE`が`16`である。参照アプリ以外の対象でこの指定が欠けている場合は、計測を開始せずにエラーで終了する。意図的に輪郭込みで比較する場合に限り`capture_dense_off`へ理由文字列を記載する。

次の異常が検出された回は`ANOMALY`を標準エラーへ出力して集計から除外または停止する。

- 静止区間の前後に予測線の消去漏れなどが残り、両端静止区間の較正オフセット差が10pxを超えた回は`ink dwell offsets disagree`として終了コード3で停止する。
- キャンバス背景が透明市松模様になってインク検出数が0件になった回、または比較相手の半分未満の検出数に落ちた回は終了コード3で停止する。
- Windowsで対象ウィンドウが背面に隠れ、`app_foreground_capture=False`かつ`frame_swapped`数が表示周期期待値の80%未満に落ちた回は背面スロットリングと判定して集計から除外する。
- macOSでアクセシビリティまたは画面収録の権限がない場合、キャンバス白領域が300px未満の場合、または計測中100サンプルごとの前面確認で対象ウィンドウが最前面から外れた場合は、誤入力防止のため即座に入力を止めて終了コード1で停止する。
- Linux GNOMEでスクリーンセーバー復帰後もロック画面が解除されていない場合は終了コード1で停止する。

#### 複数ホストの一括交互計測と統計判定規則

複数の機器や変更前後のビルドをまとめて比較する際は`scripts/perf/run.py`を使用する。`scripts/perf/hosts.example.json`をGit管理外の`build/perf/hosts.json`へコピーし、各ホストへの接続方法と起動コマンドを記述して実行する。なお起動コマンドでNixストア内のバイナリーを指す場合は、ガベージコレクションで消えないよう必ず`nix build --out-link`等で作成したGCルート経由のパスを指定する。

```sh
scripts/perf/run.py --scenario scripts/perf/scenarios/pen-light.json --hosts build/perf/hosts.json \
  --label <名前> [--only windows,linux] [--baseline <基準JSON>] [--summary <集計出力.json>] \
  [--baseline-out docs/perf/baselines/<名前>.json]
scripts/perf/run.py --scenario scripts/perf/scenarios/pen-light.json --hosts build/perf/hosts.json \
  --analyze-only <既存結果ディレクトリー>
```

進行状況は`build/perf/events.log`へ1イベント1行のTSV形式でリアルタイムに追記され、`tail -F`で追跡できる。同一対象で同じ原因の失敗が2回連続した場合は`target-abandoned`を記録してその対象を打ち切り、Windowsで`%LOCALAPPDATA%\kritacrash.log`のクラッシュ件数増加が2回連続した場合は終了コード7で停止する。

統計比較と合否判定は次の規則で行う。

- 比較する対象どうしは同一機器、同一ウィンドウ・キャンバス寸法、同一設定で1回ずつ交互に計測する。
- 各対象の最初の`warmup_runs`回は起動キャッシュ等のウォームアップとして集計から外し、有効な実行回が`runs`回に達するまで計測する。集計窓は直近の連続した`runs`回とし、ばらつきの小さい回を恣意的に選び直すことはしない。
- `hosts.json`で変更後の対象に`"before": "<変更前の対象名>"`を指定すると、両者の有効回を計測順に対にし、指標ごとに回別中央値の差の平均に対する95%信頼区間をt分布で算出する。差は変更後から変更前を引いた値であり、信頼区間全体が0未満なら改善、0超なら悪化として判定列を`check`にし終了コード1を返す。信頼区間が0をまたぐ間は上限`max_runs`回まで両対象に計測回を追加し、`max_runs`に達しても0をまたぐ場合は改善未確認の`not shown`として`settle.unsettled`に記録する。開始総数の上限はウォームアップと失敗回を含めて`warmup_runs + 2 × max_runs`回である。
- 各回のキャンバス寸法、フレーム寸法、表示倍率、リフレッシュレートを`conditions`として記録し、集計窓内で寸法が2%超、リフレッシュレートが1Hz超、または倍率が変化した場合は警告を注記する。基準JSONとの比較で同閾値を超えて条件がずれている場合は`check`として差分算出を行わない。
- `"reference": true`を付けた対象はそのホストの参照アプリとなり、表の`minus reference`列に各対象の中央値と参照アプリの中央値の差が表示される。X11とWaylandのように1ホストに複数の参照アプリがある場合は`"against": "<参照対象名>"`で対応先を指定する。
- 移動速度別の遅延比較には`pen-light-speed-0p5.json`、`1p5.json`、`3p0.json`および速度急変を含む`pen-light-speed-varied.json`を使用する。

#### Wintabマッピング範囲の実機確認

WindowsでWintab入力を選んだ際、標準のQtがタブレット座標を常に仮想デスクトップ全体へマッピングする制約を補うため、`KisWintabPacketPeeker`で`WTPacketsPeek`から生座標を読み取り、`lcSysOrg`および`lcSysExt`の設定範囲に合わせて`QTabletEvent`の座標を差し替えている。近接開始時の最初の押下で`QCursor::pos()`との乖離が2pxを超える場合は`KisWintabTrust`によりその近接中の差し替えを抑止する。Qtを更新した際は実ペンで次の6段階を確認する。

1. `LIBREPAINT_LATENCY_LOG`を設定し、`librepaintdisplayrc`で`useWin8PointerInput=false`すなわちWintabを選択して起動する。
2. `probe.csv`に`wintab_peek`が出力されることを確認する。
3. ペンをホバー移動させ、`wintab_fix`でパケット照合と座標差し替えが記録されることを確認する。
4. 押下のたびに`wintab_trust`が出力されることを確認する。
5. タブレット対応範囲に画面左半分の任意矩形を指定し、タブレット全面で描いた線が画面左半分に収まることを確認する。
6. 確認後に環境変数と`librepaintdisplayrc`の設定を元へ戻す。

#### 実ストロークの記録と再生

予測線のオフライン評価には実機で描いたストローク記録を使用する。環境変数`LIBREPAINT_STROKE_RECORD`に出力ファイルパスを指定して起動すると、ペン入力の時刻、座標、筆圧、傾き、回転、接線筆圧、ボタン、デバイス種別が`librepaint-stroke-record`形式のJSONとして保存される。ペン離脱の2秒後およびアプリ終了時にアトミックに書き出される。

記録ファイルの要約統計は`scripts/perf/strokes/stroke_record.py summary <ファイル>`で確認でき、回帰評価用の参照ストロークは`scripts/perf/strokes/`に保管する。

#### WindowsのUI・ペン統合E2E自動確認

Windows実機におけるクリップボード、タブ切り替え、日本語キーボード配列、リサイズ時のちらつき、ペン境界動作の回帰確認は`scripts/perf/check.py`で一括実行する。Windows側では`Q4Check.cs`と`windows_capture.exe --monitor`で証跡ファイルだけを収集し、Linux側で合否判定を行って`checks.json`へ出力する。

```sh
./scripts/run-shared-test-env python3 scripts/perf/check.py \
  --scenario scripts/perf/scenarios/q4-e2e.json \
  --hosts build/perf/hosts.json --label q4-e2e --only windows
python3 scripts/perf/check.py --scenario scripts/perf/scenarios/q4-e2e.json \
  --hosts build/perf/hosts.json --analyze-only build/perf/q4-e2e-<日時>
```

| 検査項目 | 実行内容 | 合格条件 | 証跡ファイル |
| --- | --- | --- | --- |
| クリップボード | 透過画素を含む96×64画像を開き、`Ctrl+A`と`Ctrl+C`の後に`EnumClipboardFormats`を検査する | `PNG`形式が存在して`CF_DIB`系が存在せず、復号したRGBA画素が元画像と8ビット値で1階調以内に収まる | `clipboard-formats.txt`、`clipboard-png.png`、`clipboard-source.png` |
| タブの題名 | 異なる2文書を開いて`Ctrl+Tab`で往復する | `GetWindowText`のウィンドウタイトルが文書A→文書B→文書Aの順に切り替わる | `tabs.txt` |
| 日本語配列 | 日本語レイアウト`00000411`を有効化して`SendInput`で`Ctrl+Tab`を送る | レイアウト変更後にタブが切り替わり、キー解放後にCtrl、Alt、Shift、Winの押下状態が残留しない | `keyboard.txt` |
| ちらつき | `windows_capture --monitor`実行中にウィンドウサイズ変更と設定ダイアログ開閉を行う | 全面白フレームおよびサイズ変更後の未更新フレーム数が許容上限以内に収まる | `flicker.csv`、`flicker-log.txt`、`dialog.txt` |
| ペン境界動作 | 合成ペンでキャンバス出入り、境界横断線、単線、長押し、単点タップ、枠外からの復帰、起動直後の描線を実行する | 輪郭の表示・消去、境界横断時の連続描線、長押しコンテキストメニュー`#32768`の不発、復帰後の輪郭再表示がすべて成立する | `pen/`配下のログとキャプチャ画像 |

物理ペンの近接ホバーや2本指パン・ズームなど合成入力で再現できない項目は`checks.json`に`not_reproducible`として記録されるため、リリース前に実機で確認する。

#### Linuxの表示バックエンド別UI自動確認

Linuxでは`QT_QPA_PLATFORM`未設定時、`libs/global/KisQpaPlatformChoice.h`の規則によってWaylandセッションでは`wayland`、それ以外では`xcb`が既定で選ばれる。各バックエンドでペンの筆圧・傾き配送、ポップアップ表示、切り離しパネル、複数ウィンドウ、ポップアップパレット、選択操作バーが正常に描画されることを`scripts/perf/ui-check/`で検証する。ホスト側では`/dev/uinput`への書き込み権限を持つ`uinput`グループ設定と、Xorg・KWinコンテナ実行用の`docker`グループ権限が必要である。以下の`<起動スクリプト>`には、増分構築の節で示した環境設定付きの起動ラッパースクリプトを指定する。

```sh
# GNOME Wayland実セッション上での検証
scripts/perf/ui-check/run-ui-check.sh <出力先>/ui-check-wayland -- \
  env QT_QPA_PLATFORM=wayland LIBREPAINT_L1_MAXIMIZE_WINDOW=1 <起動スクリプト> --nosplash
python3 scripts/perf/ui-check/check_ui.py <出力先>/ui-check-wayland/states.jsonl --platform wayland

# Dockerコンテナ内Xorg＋Openbox＋ソフトウェアGLX上でのxcb経路の検証
nix-build scripts/perf/ui-check/xorg-env.nix -o build/perf/xorg-env
UI_CHECK_SESSION=xorg scripts/perf/ui-check/run-ui-check.sh <出力先>/ui-check-xorg -- \
  <起動スクリプト> --nosplash
python3 scripts/perf/ui-check/check_ui.py <出力先>/ui-check-xorg/states.jsonl --platform xcb

# Dockerコンテナ内KWin仮想出力上でのWaylandコンポジタ互換検証
nix-build scripts/perf/ui-check/kwin-env.nix -o build/perf/kwin-env
UI_CHECK_SESSION=kwin scripts/perf/ui-check/run-ui-check.sh <出力先>/ui-check-kwin -- \
  env LIBREPAINT_L1_MAXIMIZE_WINDOW=1 <起動スクリプト> --nosplash
python3 scripts/perf/ui-check/check_ui.py <出力先>/ui-check-kwin/states.jsonl --platform wayland --no-pen
```

KWinの仮想出力モードでは`/dev/uinput`デバイスが読まれないため`kwin_click.py`の擬似クリックでポップアップを開き、ペン入力検査は`--no-pen`で省略してGNOMEおよびXorg側の検査で担保する。

#### wgpu組み込み検証アプリ

ネイティブ子ウィンドウへのwgpuレンダラー統合を単体で検証・計測するための最小試験アプリを`scripts/perf/wgpu-embed/`に置いている。`--canvas gl`で`QOpenGLWidget`、`--canvas wgpu`でネイティブ子ウィンドウ上のwgpuを選択でき、表示モードは`--present`で`fifo`、`mailbox`、`immediate`から切り替える。子ウィンドウへのペンイベント到達、ツール装飾とオーバーレイウィジェットの重畳表示、および`QOpenGLWidget`との表示遅延比較の3点を検証できる。

```sh
# Linuxでのビルドと確認
scripts/perf/wgpu-embed/build.sh
scripts/perf/wgpu-embed/check.sh wgpu wayland <出力先>/wgpu-wayland mailbox

# macOSでのビルドとスナップショット確認（Metalバックエンドのため即時表示はimmediateを指定）
scripts/perf/wgpu-embed/build.sh
build/perf/wgpu-embed/wgpu-embed-check --canvas wgpu --present immediate --demo --overlay-widgets &
<macos_captureのパス> --window-pid $! --out <出力先> --snapshot

# LinuxからWindows向けのMinGWクロスビルド（出力先: build/perf/wgpu-embed-windows/deploy）
scripts/perf/wgpu-embed/build-windows.sh
```

GNOME Wayland環境でQt自身のクライアント側ウィンドウ装飾が描かれる構成では、ネイティブ子ウィンドウの上に非ネイティブQtウィジェットを重ねると背面へ隠れ、ネイティブ化したウィジェットではQt 6.12.0の`QWaylandShmBackingStore::flush`がウィンドウ枠の余白を加算しないためにタイトルバー分だけ描画位置が下へずれる既知の制約がある。`xcb`経路またはウィンドウ枠を消したWayland表示ではずれなく重畳される。

### クイックシェイプの検証

クイックシェイプの形状当てはめ、指接触判定、プレビュー描画、ストローク確定はまず次の契約テストで検証する。

```sh
run-test KisQuickShapeContractTest
run-test KisFingerHoldDetectorContractTest
run-test KisQuickShapePreviewContractTest
run-test FreehandStrokeContractTest
run-test kis_display_color_transform_test
```

実機確認では次の操作を一通り検証する。

- フリーハンドで描いた直線、楕円、多角形、円弧の終端を500ms保持して編集モードへ移行し、ペンを置いたまま直線の伸縮・始点越え移動、図形の拡大縮小と回転、ホールド開始位置への復帰を確認する。
- 弱い筆圧と強い筆圧、および質感やランダム性を持つブラシで編集へ移行し、太さ・不透明度・質感が変形中もちらつかず保たれ、ペン離脱後に文書解像度で描画されることを確認する。
- 消しゴム、合成モード、選択範囲、ミラー描画がペン離脱後の確定描画へ設定どおり適用され、Undo1回で取り消せてRedoで復元できることを確認する。
- モバイルでは指を触れている間だけ、デスクトップではShiftキーを押している間だけ正円や正多角形、15度刻みの角度へ整い、離すと元の形に戻り、触れたままペンを離すと正則形状で確定することを確認する。あわせて描画中に置いた手のひらで誤って切り替わらないことと、Androidでペン離脱直後の次のストローク始点が欠けないことを確認する。

## デスクトップ

### 更新通知機能

デスクトップ版のようこそ画面には新着リリース確認のトグルスイッチがあり、設定は`librepaintrc`の`CheckForUpdates`に保存される。既定値は無効であり、利用者が明示的に有効化するまで外部通信は一切行われない。有効時は起動時にGitHub Releasesの最新タグを照会し、`LIBREPAINT_VERSION_STRING`より新しい版が存在する場合にのみリリースページへのリンクを表示する。実装は`libs/application/ui/update/`にあり、CMakeオプション`ENABLE_UPDATERS`はデスクトップで有効、AndroidとiPadOSで無効となっている。

```sh
run-test KisManualUpdaterContractTest
```

### macOS

Apple Silicon Mac上でビルドとパッケージ化を行う。レシピは[nix/macos/krita.nix](../../nix/macos/krita.nix)と`flake.lock`で定義している。

```sh
nix build .#librepaint-macos
open result/bin/LibrePaint.app
```

`nix build .#librepaint-macos`の出力はNixストア上の依存ライブラリーを参照する開発用バンドルである。配布用のスタンドアロン`.app`は`nix build .#librepaint-macos-standalone`で作成する。この派生物では`macos-deploy.py`が実行され、依存Mach-OとPython／PyQt6内蔵Framework、プラグイン、データ資産がバンドル内部へ収集されて相対パス参照へ書き換えられ、`audit-macos-bundle.py`でarm64アーキテクチャ、依存閉包、iconv ABIが監査される。Developer ID署名には発行者の鍵が要るため、Nixの出力は未署名のまま残し、作業ディレクトリーへ複製してから`macos-deploy.py --sign-app`で署名と署名状態の監査を行う。

```sh
nix build .#librepaint-macos-standalone
cp -R result/LibrePaint.app <作業ディレクトリー>/standalone/LibrePaint.app
python3 packaging/macos/macos-deploy.py \
  --sign-app <作業ディレクトリー>/standalone/LibrePaint.app \
  --source "$PWD"
```

既定ではアドホック署名が行われる。Developer ID署名を行う場合は`--signing-identity <識別名>`または環境変数`MACOS_CODESIGN_IDENTITY`を指定する。続いて空の作業ディレクトリー上でDMGを生成して監査する。

```sh
python3 <リポジトリパス>/packaging/macos/macos-apptodmg.py \
  <作業ディレクトリー>/standalone/LibrePaint.app \
  --media-path <リポジトリパス>/packaging/macos \
  --dmg_name LibrePaint-<版番号>-aarch64-macos
<リポジトリパス>/scripts/platform/check-macos-release-dmg \
  _packaging/LibrePaint-<版番号>-aarch64-macos.dmg
```

Finderのサムネイル表示、Quick Lookプレビュー、Spotlight検索インデックス登録は`krita/integration/`の3つの拡張モジュールで提供している。

- `Contents/PlugIns/LibrePaintThumbnail.appex`および`LibrePaintPreview.appex`：`.kra`、`.krz`、`.ora`、`.procreate`、`.clip`の保存済みプレビュー画像を返す。256px以下の要求では`preview.png`や`Thumbnails/thumbnail.png`を優先し、それ以上のサイズとプレビュー表示では`mergedimage.png`を優先する。`.procreate`では`QuickLook/Thumbnail.png`を読み、`.clip`ではシステムの`libsqlite3`を用いてSQLiteテーブル`CanvasPreview`のPNGを読む。
- 型宣言と既存アプリとの共存：`.procreate`は`si.savage.procreate.document`を`UTImportedTypeDeclarations`で参照し、`CFBundleDocumentTypes`には含めないことで既定の関連付けを変更しない。`.clip`はCLIP STUDIO PAINT本体が存在する環境で本体側の拡張`jp.co.celsys.CLIPSTUDIOPAINT.clip`が常に優先されるよう、補助識別子`io.github.serika12345.librepaint.clip-document`を`UTImportedTypeDeclarations`のみで宣言している。
- `Contents/Library/Spotlight/LibrePaintSpotlight.mdimporter`：`.kra`、`.krz`、`.ora`の`maindoc.xml`、`documentinfo.xml`、`stack.xml`から画像寸法、色空間、解像度、レイヤー名、作成者名を抽出する。
- アプリ拡張はApp Sandbox権限付きで署名されている必要があるため、`install-macos-incremental`と`macos-deploy.py`では`krita/integration/common/appex_sandbox.entitlements`を付与して署名する。

拡張機能の契約テストと実機での登録確認コマンドは次のとおりである。`lsregister`は`/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/`配下にある。確認後は`pluginkit -r`と`lsregister -u`で開発用登録を解除する。

```sh
ctest --test-dir build/tdd-macos -R 'LibrePaintStoredPreviewContractTest|LibrePaintSpotlightCreatorContractTest'
python3 scripts/tests/test_thumbnail_type_declarations.py
lsregister -f <展開先>/bin/LibrePaint.app
pluginkit -a <展開先>/bin/LibrePaint.app/Contents/PlugIns/LibrePaintThumbnail.appex
pluginkit -a <展開先>/bin/LibrePaint.app/Contents/PlugIns/LibrePaintPreview.appex
pluginkit -m -A -vv -i local.librepaint.macos.dev.thumbnail
qlmanage -p <文書ファイル>
mdimport -t -d1 -o <出力plist> <文書ファイル>
```

### Linux

x86_64 Linux上で依存派生物、アプリケーション本体、配布用AppImageを構築する。

```sh
nix build .#linux-dependencies --no-link
nix build .#librepaint-linux
nix run .#librepaint-linux
```

通常パッケージ導入時のファイルサムネイルは`krita/thumbnailer/`から構築される`librepaint-thumbnailer`と`share/thumbnailers/librepaint.thumbnailer`で提供する。文書の再描画を省き、`.kra`・`.krz`・`.ora`の埋め込みプレビュー、`.procreate`の`QuickLook/Thumbnail.png`、`.clip`の`CanvasPreview`テーブル内PNGを取り出して縮小する。共有MIMEデータベースに未定義の`.procreate`には`share/mime/packages/librepaint-procreate.xml`で`application/x-procreate`を宣言し、`.clip`には`librepaint-clip.xml`でIANA登録済みの`image/vnd.clip`と先頭8バイトマジック`CSFCHUNK`を宣言する。デスクトップエントリの対応形式には載せないため、ファイルをダブルクリックした際の既定アプリは変更されない。

```sh
run-test LibrePaintThumbnailContractTest
librepaint-thumbnailer <入力ファイル> <出力PNG> <ピクセル寸法>
```

AppImageから起動した場合は、GNOMEのサムネイル生成サンドボックスが`/usr`以外を隔離してホーム上のAppImage本体を実行できない制約に対応するため、初回起動時に利用者の同意を得て`~/.local/share/thumbnailers/librepaint-appimage.thumbnailer`を書き出す。この登録ファイルでは`krita/thumbnailer/appimage-thumbnailer.py`の処理を`Exec`行へ直接埋め込み、システムの`/usr/bin/python3`で埋め込みプレビュー画像を抽出する。既存のサムネイル登録がある形式、既定アプリが関連付け済みの`.procreate`と`.clip`、Python標準ライブラリーにSQLiteモジュールがない環境の`.clip`、および`update-mime-database`もMIME宣言もない環境の`.procreate`と`.clip`は登録対象から除外される。後から設定の「その他」または以下のコマンドライン引数で登録・解除を切り替えられ、解除時はLibrePaintが作成したファイルだけを削除する。

```sh
LibrePaint-<版番号>-x86_64.AppImage --add-thumbnails
LibrePaint-<版番号>-x86_64.AppImage --remove-thumbnails
run-test KisAppimageThumbnailsContractTest
```

配布用AppImageおよび差分更新用の`.zsync`ファイルは次のコマンドで構築する。AppImage内部には`appimageupdatetool`とGitHub Releasesの最新`.zsync`を指す更新情報が埋め込まれており、ようこそ画面で更新確認を有効にすると差分更新を利用できる。

```sh
nix build .#librepaint-linux-appimage --out-link LibrePaint-x86_64.AppImage
nix build .#librepaint-linux-appimage-zsync --out-link LibrePaint-x86_64.AppImage.zsync
```

リリース時にGPG鍵でAppImageへ署名する場合は`scripts/platform/sign-appimage`を使用する。AppImage内の`.sha256_sig`および`.sig_key`セクションへ署名と公開鍵が埋め込まれ、署名後のバイナリーに合わせて`.zsync`も再生成される。実行には`gpg`、`objdump`、`zsyncmake`が必要である。

```sh
scripts/platform/sign-appimage LibrePaint-<版番号>-x86_64.AppImage <GPG鍵ID>
scripts/platform/sign-appimage --verify LibrePaint-<版番号>-x86_64.AppImage
```

AppImage生成時には`scripts/platform/audit-linux-appimage.py`が自動実行され、全ELFバイナリーのインタープリター、共有ライブラリー解決、RPATH／RUNPATHへの空要素やNixストア残存の不在、必須プラグイン・Python／PyQt6・G'MIC・FFmpeg／MLT・Qt XCB／Wayland・アイコン・フォント構成の収録、およびヘッダーや静的アーカイブ等の不要な開発用ファイルの除外が検査される。ホスト側パスとして許可されるのはGPUドライバー用の`/run/opengl-driver/lib`と`/run/opengl-driver-32/lib`のみである。

なおLinuxの色管理モジュール`libs/color`ではQt DBusの検出有無によって`kritacolord`とダミー実装が切り替わるため、検出条件を変更した際は標準構成と`-DHAVE_DBUS=ON`構成の双方で`KisColorManagerPublicApiTest`および`KisColordPublicApiTest`を実行する。

### Windows

x86_64 Linuxホスト上の`x86_64-w64-mingw32`クロス環境からビルドする。日常の増分ビルドでは引数なしの`build-incremental windows build`を使い、`krita.dll`、`libkrita*.dll`、全プラグインDLLをまとめて更新する。ターゲット名に`krita`だけを指定するとプラグインDLLが更新されないため、実機へ転送するビルドではターゲット指定を省略する。

クリーンな配布用パッケージ、ポータブルZIP、NSISインストーラーは次のコマンドで構築する。

```sh
nix build .#windows-dependencies --no-link
nix build .#librepaint-windows
nix build .#librepaint-windows-archive
nix build .#librepaint-windows-installer
```

- `librepaint-windows`：`result/bin/LibrePaint.exe`およびQt 6、Python／PyQt6、G'MIC、FFmpeg／MLT、翻訳、フォント一式を含むポータブルディレクトリーを出力する。
- `librepaint-windows-archive`：`result/LibrePaint-<版番号>-x86_64-windows.zip`を出力する。展開先に依存せず起動できるよう、最上位階層に`%COMSPEC%`経由で相対パスの`bin\LibrePaint.exe`を起動する3種のショートカット`LibrePaint.lnk`、`LibrePaint-animation.lnk`、`LibrePaint-minimal.lnk`を`scripts/platform/make-windows-shortcut.py`で生成して同梱する。
- `librepaint-windows-installer`：[installer_krita.nsi](../../packaging/windows/installer/installer_krita.nsi)をLinux上の`makensis`でコンパイルし、`result/LibrePaint-<版番号>-x86_64-windows-setup.exe`を出力する。既定の導入先は`C:\Program Files\LibrePaint (x64)`であり、管理者権限で導入する。

エクスプローラーのサムネイル統合は次のとおり他の導入済み製品と競合しない設計としている。

- `.kra`、`.krz`、`.ora`：SHA-256固定で同梱するKritaシェル拡張DLLを使用する。ただし端末にKrita本体または同シェル拡張が既に登録されている場合はDLLの導入を省略し、既定のプログラムが登録済みの場合はそれを維持したまま「プログラムから開く」の候補にだけLibrePaintを追加する。
- `.procreate`および`.clip`：`packaging/windows/thumbnails/`から形式別にビルドする単体64ビットCOM DLLでそれぞれ`QuickLook/Thumbnail.png`と`CanvasPreview`のPNGをWIC経由で縮小して返す。zlib、SQLite、C++ランタイムを静的リンクしているため外部DLLへの依存を持たない。拡張子に既定のプログラムも他社サムネイルハンドラーも存在しない端末に限り`shellex`のサムネイル項目だけを登録し、アンインストール時は自身のDLLを指している登録だけを削除する。

```sh
nix build .#librepaint-windows-procreate-thumbnail
nix build .#librepaint-windows-clip-thumbnail
```

ホストの負荷を抑えてWindows増分ビルドを走らせる場合は、並列実行中の他ジョブがないことを確認した上でsystemdのユーザーユニットとして直列に実行する。

```sh
systemctl --user list-units "q*" "librepaint-*" "l1-*" "l2-*" "win-*" --no-legend
systemd-run --user --unit=librepaint-win-configure --collect --wait \
  --working-directory "$PWD" \
  bash -lc './scripts/build-incremental windows configure'
systemd-run --user --unit=librepaint-win-build --collect --wait \
  --working-directory "$PWD" \
  bash -lc 'CMAKE_BUILD_PARALLEL_LEVEL=5 ./scripts/build-incremental windows build'
python3 scripts/platform/check-windows-dll-imports.py
```

実機へ転送する前に`check-windows-dll-imports.py`を実行し、`bin/`内の全DLLと`LibrePaint.exe`のインポートシンボルに欠落が0件であることを確認する。配布用ZIP作成時には`scripts/platform/audit-windows-package.py`が自動実行され、全PEバイナリーのx86_64種別、DLLベース名の一意性、インポート解決、必須ランタイム部品の収録、不要な開発・テスト成果物の除外が検査される。

Windowsビルドでは標準のQt 6パッケージをMinGWクロスビルドして使用し、デスクトップOpenGL経路を用いる。なおMinGW向け`libjxl`では[Issue #68](https://github.com/serika12345/librepaint/issues/68)の暫定回避としてAVX2・AVX-512経路を無効化しSSE経路を使用している。実機でJPEG XLの往復変換をコマンドライン検証する際はコンソール入口の`bin\LibrePaint.com`を使用する。

```powershell
.\bin\LibrePaint.com --version
.\bin\LibrePaint.com --nosplash --resource-location <検証用リソース保存先> `
  --export --export-filename <出力PNG> <入力JXL>
```

また`winquirks/unistd.h`を変更した場合は、Windows実機のVisual Studio開発者コマンドプロンプト上でMSVC契約テストをビルドして実行する。

```powershell
cmake -S winquirks/tests -B build/winquirks-msvc -A x64
cmake --build build/winquirks-msvc --config RelWithDebInfo
ctest --test-dir build/winquirks-msvc -C RelWithDebInfo --output-on-failure
```

## Android

x86_64 Linuxホスト上で`arm64-v8a`および`x86_64`向けにクロスビルドする。`x86_64`出力はLinux上のWaydroidでも検証できる。SDK／NDK、Qt／KF6、JDK／Gradleのバージョン定義は[nix/android](../../nix/android)、`flake.lock`、`nix/android/gradle-deps.json`を参照する。

### APKとAABの構築

```sh
build-incremental android configure
build-incremental android plan krita
build-incremental android build krita
build-incremental android package-product
build-incremental android-x86_64 build krita
```

APKとAABは、Nixの配布パッケージと`package-product`のどちらでも`packaging/android/package-product`で組み立てられる。このスクリプトでは、インストール済みの本体ライブラリーを`packaging/android/package.cmake`の小さなCMakeプロジェクトへ取り込み、依存ライブラリー、本体、`qtforandroid`の順に重ねた実行時のファイルからGradleでAPKとAABを作る。Gradleは`packaging/android/apk/gradlew`から環境変数`LIBREPAINT_ANDROID_GRADLE_WRAPPER`のラッパーで起動され、`nix/android/gradle-deps.json`に固定した依存だけが使われる。増分構築の成果物は構築木の`product-package/out/`に出力される。

クリーンな配布用成果物は次のコマンドで作成する。各`result/`配下に`.apk`と`.aab`が出力され、ビルド中にABI、ELF構造、16KiBページ境界整列、単一の共有C++ランタイム、プラグイン・資産構成、ManifestのSDK条件、および共有ライブラリー間で`dynamic_cast`・`typeid`・例外捕捉に使われるC++ RTTI型情報の一意性が自動監査される。共有ライブラリーをまたぐ新しい多態型や例外型を追加した場合は`audit-android-cross-library-rtti.py`の監査対象へ登録する。

```sh
nix build .#librepaint-android
nix build .#librepaint-android-x86_64
```

QtのAndroidプラットフォームプラグイン`qtforandroid`は、`nix/android/qt-platform-plugin.nix`により単体派生物としてパッチを適用してビルドし、APK・AABのパッケージ段階で`qtbase`標準のプラグインと差し替えている。これによりプラットフォームプラグインの修正時にQt全体や本体ライブラリーの再コンパイルが発生しない。

### 文書フォルダー公開とサムネイル

`LibrePaintDocumentsProvider`によってアプリ専用外部領域`getExternalFilesDir`がAndroidのシステムファイルピッカーおよび「Files」アプリへ公開され、`.kra`、`.krz`、`.ora`、`.procreate`、`.clip`の埋め込みプレビュー画像がサムネイルとして返される。「Files」アプリのリスト表示では一般画像・動画のみにサムネイルが出る仕様のため、グリッド表示へ切り替えて確認する。Androidでは各ストレージプロバイダー自身がサムネイルを返す仕組みであるため、共有ストレージ側に置かれたファイルのサムネイルはシステム側のプロバイダーの管轄となる。実機でのクエリー確認コマンドは次のとおりである。

```sh
adb shell content query --uri content://io.github.serika12345.librepaint.dev.documents/root
adb shell content query --uri content://io.github.serika12345.librepaint.dev.documents/document/root/children
```

### 実機・Waydroidでの自動テスト実行

単体テストターゲットを専用APKへパッケージ化し、ADB接続先端末への導入、実行、xUnit XMLおよびlogcatの`test-results/<target>/`への回収、アンインストールまでを1コマンドで実行できる。ARM64実機では`android-x86_64`を`android`へ置き換える。

```sh
build-incremental android-x86_64 package-test KisCurveOptionModelTest
adb connect <接続先>
build-incremental android-x86_64 run-test KisCurveOptionModelTest [adbシリアル]
```

変更領域に応じて次の境界契約テストを実機上で実行する。

- 共有ライブラリー間のストロークジョブ受け渡し変更時：`FreehandStrokeContractTest`および`FilterStrokeLibraryBoundaryContractTest`を実行する。
- AndroidファイルピッカーのコンテンツURI読み書き変更時：空白を含むファイル名の往復を検証する`KisAndroidContentUriContractTest`を実行する。
- クラッシュハンドラー変更時：ARM64実機上で子プロセスにSIGTERMを送って`unwindstack`のバックトレース出力を確認する`KisAndroidCrashHandlerContractTest`および`KisCrashSignalHandlerSetupContractTest`を実行する。

### GitHub Releases向けの署名と公開手順

公開版のアプリ識別子は`io.github.serika12345.librepaint`、表示名は`LibrePaint`であり、`versionName`と`versionCode`および最小SDKバージョンは[build.gradle](../../packaging/android/apk/build.gradle)で管理する。公開対象ABIは`arm64-v8a`と`x86_64`の2種類である。

初回準備として、プロジェクト所有者がリポジトリ外の安全な領域で有効期間25年以上のPKCS12配布鍵`librepaint-release`を生成し、原本と暗号化バックアップを分離保管する。

```sh
keytool -genkeypair -keystore <リポジトリ外の保管先>/librepaint-release.p12 \
  -storetype PKCS12 -alias librepaint-release -keyalg RSA -keysize 4096 \
  -validity 10000 -dname "CN=LibrePaint Android Release, O=LibrePaint, C=JP"
keytool -list -v -keystore <リポジトリ外の保管先>/librepaint-release.p12 \
  -alias librepaint-release
```

公開証明書のSHA-256指紋をGitHubの`android-release`環境変数`ANDROID_RELEASE_CERT_SHA256`に登録し、base64化した鍵本体を`ANDROID_RELEASE_KEYSTORE_BASE64`、パスワードを`ANDROID_RELEASE_STORE_PASSWORD`および`ANDROID_RELEASE_KEY_PASSWORD`の環境シークレットへ登録する。`android-release`環境には所有者承認と`develop`ブランチ制限を設定する。秘密鍵、パスワード、実際の保管場所や運用状態は公開文書、Issue、ログ、リポジトリ、Nixストアのどこにも書き込まない。

リリース作成時は対象タグのコミットを固定し、x86_64 Linux構築ホストで両ABIの公開用未署名APKと、上書き更新テスト用の先行版未署名APKをビルドする。ネイティブコンパイル出力を両者で共有できるよう一時的に`build/release-out-links/`へリンクを置き、受け渡し完了後に一時リンクを削除する。

```sh
mkdir -p build/release-out-links
nix build .#librepaint-android-native --out-link build/release-out-links/android-native-arm64
nix build .#librepaint-android-x86_64-native --out-link build/release-out-links/android-native-x86_64
nix build .#librepaint-android --out-link result-android-arm64
nix build .#librepaint-android-x86_64 --out-link result-android-x86_64
nix build .#librepaint-android-update-baseline --out-link result-android-arm64-update-baseline
nix build .#librepaint-android-x86_64-update-baseline --out-link result-android-x86_64-update-baseline
```

4個の未署名APKを`LibrePaint-<タグ>-<ABI>-unsigned.apk`および`LibrePaint-<タグ>-update-baseline-<ABI>-unsigned.apk`の名前で作業ディレクトリーへ揃え、`sha256sum *-unsigned.apk > SHA256SUMS.android-unsigned`を作成して下書きReleaseへアップロードし、`develop`ブランチから署名ワークフロー`sign-android-release.yml`を手動起動する。なおGitHub Actionsの`workflow_dispatch`仕様を満たすため、ワークフロー定義ファイル自体は既定ブランチ`master`にも配置し、ジョブ条件で実行元を`develop`に制限している。

```sh
gh release create <タグ> --draft --verify-tag \
  --title "LibrePaint <タグ>" --notes-file <リリースノート>
gh release upload <タグ> <作業ディレクトリー>/*-unsigned.apk \
  <作業ディレクトリー>/SHA256SUMS.android-unsigned
gh workflow run sign-android-release.yml --ref develop \
  -f tag=<タグ> -f source_commit=<40桁のコミットSHA> -f version_code=<version-code>
```

署名完了後、下書きReleaseに置かれた署名済みAPKをARM64実機とx86_64 Waydroidへ新規導入し、起動、新規作成、描画、保存と再読み込み、書き出し、画面回転、スリープ復帰、Krita本体との同居を確認する。さらに先行版APKで作品を保存した状態から公開版APKを`adb install -r`で上書き導入し、データの引き継ぎを確認する。

続いてWindows ZIP、Windowsインストーラー、Linux AppImageとその`.zsync`、iOS未署名IPA、macOS DMGを同じ版番号で揃えて下書きReleaseへアップロードし、内部更新テスト用APKを下書きから削除する。公開前と公開後の双方で`scripts/platform/check-release-assets`を実行し、全配布物の構成、ハッシュ、署名証明書指紋を検査する。macOS上でLinux AppImageを展開検査する場合は、大文字・小文字を区別するHFS+スパースバンドルを一時マウントして`TMPDIR`に指定し、`WINDOWS_OBJDUMP`にPE対応の`objdump`を渡す。検査通過後に`gh release edit <タグ> --draft=false`で公開し、公開後にもう一度同じ監査スクリプトを通す。

```sh
nix develop .#android-release --command bash \
  scripts/platform/check-release-assets <タグ> <version-code> <公開証明書のSHA-256>
```

### AndroidのGradle依存更新とQt互換設定

Gradleの固定依存マニフェストを更新する際は次のスクリプトをビルドして実行し、更新後にオフラインビルドと両ABIの監査を確認する。

```sh
gradle_update_script="$(nix build --no-link --print-out-paths .#librepaint-android.gradleDepsUpdate)"
"$gradle_update_script"
```

なおAndroidの`MainActivity`では、Qtのアクセシビリティ照会とOpenGLサーフェス初期化の競合である[QTBUG-140490](https://qt-project.atlassian.net/browse/QTBUG-140490)および[QTBUG-140674](https://qt-project.atlassian.net/browse/QTBUG-140674)を回避するため、Qt起動前に`QT_ANDROID_DISABLE_ACCESSIBILITY=1`を設定している。将来のQt更新で[修正パッチ735089](https://codereview.qt-project.org/c/qt/qtbase/+/735089)相当の解消を実機で反復確認できた時点でこの設定を解除する。

## iOS／iPadOS

### MacとXcodeの準備

Apple Silicon Mac上にNix 2.31以降と、[packaging/ios/versions.env](../../packaging/ios/versions.env)で固定されたバージョンの`/Applications/Xcode.app`を用意する。出力されるIPAはarm64、iOS／iPadOS 17以降のiPhoneおよびiPadに対応し、iPhone上でもiPad向けのタッチ画面構成を使用する。

Nixデーモンには次の設定を行い、`__impureHostDeps`を明示宣言した派生物だけにXcodeへのアクセスを許可する。全派生物へ無制限に公開される`sandbox-paths`へXcodeを追加してはならない。

```nix
nix.settings.sandbox = true;
nix.settings.sandbox-fallback = false;
nix.settings.extra-allowed-impure-host-deps = [
  "/Applications/Xcode.app"
];
```

ホスト環境とXcodeバージョンの整合は、iOS開発シェル内で`check-host.sh`を実行して確認する。

```sh
nix develop .#librepaint-ios
packaging/ios/scripts/check-host.sh
```

### 増分構築とクリーンIPA構築

日常の編集には`build-incremental ios`を使用する。意図しないフルリビルドを防ぐため、通常の`build`と`deploy`は200ステップを超えるビルド計画を拒否する。大規模な変更後には計画を確認した上で`bootstrap`を実行するか、`KRITA_IOS_INCREMENTAL_MAX_STEPS`で上限を明示変更する。

```sh
build-incremental ios path
build-incremental ios bootstrap
build-incremental ios plan
build-incremental ios build
```

クリーンな`.app`バンドルと未署名IPAは次のコマンドで構築する。`librepaint-ios-app`の派生物ではアプリがコンパイルとインストールだけを経て作られ、アプリの検査は、このアプリを入力に取る派生物`krita-ios-app-inspection`で実行される。IPAの派生物は検査の派生物に依存するので、`librepaint-ios-ipa`を構築すると静的リソースの境界、アーキテクチャと最小OSとSDKのバージョン、QtとQMLとLibrePaintの静的プラグイン、GSL、FFTW3、MLT 7、FFmpeg、SDL2の静的リンクシンボル、`share`の必須ファイルが検査される。実行時データの検査には、増分構築の配備スクリプト`deploy-altstore.sh`と同じ`inspect-runtime-data.sh`が使われる。続いて、IPAの派生物において同梱資産が`installed-asset-licenses.json`と照合される。検査スクリプトを編集した場合は、検査の派生物とIPAだけが構築し直される。

```sh
nix build .#librepaint-ios-app --out-link build-ios/nix-results/librepaint-ios-app
nix build .#librepaint-ios-ipa --out-link build-ios/nix-results/librepaint-ios-ipa
```

アプリは、構成の段階で構築木に書き出される`ios-app-install.cmake`でインストールされる。このスクリプトは`packaging/ios/app-install.cmake.in`から作られ、インストール先の直下に`LibrePaint.app`を置き、実行時データをバンドル内の`LibrePaint.app/share`へ置く。最上位の`CMakeLists.txt`において、ECMの`KDE_INSTALL_BUNDLEDIR`をインストール先の直下に向け、`KDE_INSTALL_DATADIR`と`KDE_INSTALL_LOCALEDIR`をバンドル内の`share`に向けている。インストールでは既定の部品だけが入る。プラグインと本体のライブラリーは、最上位の`CMakeLists.txt`で定義する`KRITA_PLUGIN_INSTALL_ARGS`と`KRITA_INSTALL_TARGETS_DEFAULT_ARGS`でインストールされ、静的アーカイブは部品`Devel`に属する。このため、実行ファイルにリンクされたアーカイブはインストール先に置かれない。Nixのパッケージと`build-incremental ios deploy`の両方がこのスクリプトを実行するので、2つのIPAは同じバンドルを含む。

### AltStore経由の実機配備

実機をUSB接続してロック解除、このMacへの信頼、開発者モードを有効化し、端末側のAltStoreとMac側のAltServerが同一ローカルネットワーク上で通信できる状態にして次のコマンドを実行する。

```sh
xcrun devicectl list devices
build-incremental ios deploy [device-id]
```

`device-id`を省略すると最初に見つかった利用可能なCoreDeviceが選ばれ、増分ビルド、バイナリー・静的リソース・資産監査、IPA作成、AltStore署名と転送、アプリ起動、ログ回収までが順に実行される。生成されたIPAと`librepaint.log`は`build-ios/deploy/`へ保存される。環境変数`KRITA_IOS_DEVICE`、`KRITA_IOS_BUNDLE_VERSION`、`KRITA_IOS_DEPLOY_PORT`、`KRITA_IOS_LAUNCH_SETTLE_SECONDS`で配備条件を調整でき、`KRITA_IOS_IPA_ONLY=1`を付けるとIPA書き出し時点で停止できる。

LiveContainerへ導入する場合は`build-ios/nix-results/librepaint-ios-ipa/LibrePaint-iOS-unsigned.ipa`を読み込ませ、JITなしモードで起動できる。

### Quick Lookサムネイル拡張

iPadOSの「ファイル」アプリにおける`.kra`、`.krz`、`.ora`のサムネイル表示は、macOSと実装を共有する`PlugIns/LibrePaintThumbnail.appex`で提供する。iPadOSでは同一のUTIを宣言する拡張が複数あると選択結果が不定になり、また`UTImportedTypeDeclarations`の宣言だけでも既存アプリの型解決を上書きする挙動が確認されているため、ProcreateおよびCLIP STUDIO PAINTが所有する`.procreate`と`.clip`はiPadOSのサムネイル拡張および型宣言の対象から完全に外し、アプリ本体からのファイル読み込みだけに対応している。

実機へサムネイル拡張込みで署名導入する際は、本体バンドルIDの末尾に`.thumbnail`を付けた別個のプロビジョニングプロファイルが必要である。`install-dev.sh`実行時に該当プロファイルが存在しない場合は警告を出して拡張を除外した本体のみを導入する。Xcodeの自動署名で同識別子の拡張を含むターゲットを一度実機ビルドするとApple IDへApp IDとプロファイルが作成される。iOSシミュレーターでは署名プロファイルなしで単体検証できる。

### 予測タッチとペン表示遅延の実機計測

Apple Pencilの予測タッチ経路の実機確認には`check-prediction.sh`を使用する。案内表示に従って20本以上のストロークを緩急をつけて描き、200件以上のキー更新、99%以上の照合一致率、予測点の描画と消去が満たされれば終了コード0となる。

```sh
packaging/ios/scripts/check-prediction.sh [device-id]
```

Apple Pencil入力から画面表示までの実機遅延を計測する際は、USB接続したiPad上でRecap合成ペンイベントを`testmanagerd`経由で再生し、Mac側からiPad画面を60fpsカメラ入力としてキャプチャして`capture_analyze.py`で解析する。ホバー検知を持たないiPad機種も含め共通の手順で測れるよう、計測対象は接触描画によるインクの線のみとする。

事前に`xcodebuild -downloadPlatform iOS -architectureVariant arm64`の導入、iPad側の設定におけるUI Automationの有効化、Mac側のカメラ権限許可を済ませ、署名チームIDを`IPAD_DEVELOPMENT_TEAM`に渡して実行する。キャプチャ映像が届かない場合はUSBケーブルを抜き差しして映像ストリーム接続を再確立する。

```sh
KRITA_IOS_IPA_ONLY=1 build-incremental ios deploy [device-id]
scripts/perf/ipad-pen/install-dev.sh build-ios/deploy/LibrePaint-iOS-<版>.ipa <device-id>
IPAD_DEVELOPMENT_TEAM=<チームID> scripts/perf/ipad-pen/run-ipad.sh <名前> <回数> <出力先>
python3 scripts/perf/pen-latency/capture_analyze.py <出力先>/<名前>-*
```

`run-ipad.sh`では較正用アプリ`PencilProbe`の白黒点滅をストローク再生の前後に挟み、iPad側の単調時計とMac側のキャプチャフレーム時刻のオフセットおよびドリフトを線形補間して`inject.csv`を生成する。60fps取り込みに伴う最大8.3msの標本化遅延は変更前後の双方に等しく加わるため、同一条件での前後比較で改善・悪化を判定する。

またiPadOS上で達成可能な最小表示遅延の基準値を得るため、`PencilProbe`には`-reference <mode>`引数で起動できる6種類の参照描画モード`metal-immediate`、`metal-displaylink`、`metal-predicted`、`metal-lowlatency`、`metal-immediate-present`、`pencilkit`を組み込んでいる。集計には`scripts/perf/ipad-pen/ipad_reference.py`を使用する。

### プラグインと実機検証

iOSビルドに組み込む全依存ライブラリーの構築には次のコマンドを使用する。QtとKDE Frameworksを含む最終リンクは`krita-ios-app`の構築で検証される。

```sh
nix build .#ios-dependencies --no-link
```

iOSに組み込む静的プラグインは、iOSの構成でCMakeに登録される全`MODULE`ターゲットである。プラグインを追加または削除した際は、[iOS非コード資産の境界文書](../ios/non-code-assets.md)とライセンス目録を同じ変更で更新する。

iPadOS固有の実行環境制約に合わせて次の実装構成を採っている。

- ストーリーボードドッカーのPDF出力にはQt PrintSupportに代えてQtGuiの`QPdfWriter`を使用する。
- テキストツールとテキストプロパティドッカーのQt Quick画面はQMLモジュールを実行ファイルへ静的リンクし、キャンバスの描画経路へ干渉しないよう`QT_QUICK_BACKEND=software`で描画する。新しいQMLモジュールを追加した場合は`krita/CMakeLists.txt`の`QT_QML_IMPORT_SCANNER_EXTRA_ROOT_PATHS`へパスを追加する。
- フォント探索では同梱の`krita/data/fontconfig/fonts-ios.conf`から`/System/Library/Fonts`を走査し、キャッシュをアプリのキャッシュ領域へ保存する。
- アニメーションとレコーダーの動画書き出しでは、`KisAppleVideoWriter`の`AVAssetWriter`でMP4／H.264を出力し、FFmpegライブラリーでGIFを出力する。`KisAppleVideoWriter`の契約テストは`packaging/ios/scripts/check-video-writer.sh simulator`または`macos`で実行できる。

実機受け入れ試験では次の項目を確認する。

| 確認領域 | 実機で確認する操作 |
| --- | --- |
| 描画とペン入力 | Apple Pencilの押下・移動・離脱、筆圧と傾き、パームリジェクション、ダブルタップ切り替え、Undo／Redoを確認する |
| タッチ画面とジェスチャ | ピンチズーム、回転、クイックピンチ整列、操作中の割り込み、画面回転、キャンバスのみ表示の開閉を確認する |
| ファイル入出力 | KRA、ORA、PNG、JPEGのアプリ内および外部Filesプロバイダーへの保存と再読み込みを確認する |
| バックアップと復旧 | 既存ファイルの上書き、自動保存からの復旧、外部転送失敗時の一時ファイル保持を確認する |
| OSライフサイクル | バックグラウンドからの復帰、休止中の画面回転、未保存状態の保持、メモリー警告後の描画継続を確認する |

## 保守

### Nix環境とバイナリキャッシュの保守

ローカルFlakeの再評価を伴う大きな構成作業を行う前後では、ストア内の未参照`-source`パスの件数と合計NARサイズを比較して意図しないソース複製の混入がないことを確認する。

```sh
nix-store --gc --print-dead | rg -- '-(source|librepaint-source)$' | wc -l
nix-store --gc --print-dead | rg -- '-(source|librepaint-source)$' \
  | xargs nix path-info --json -S | jq 'map(.narSize // 0) | add'
```

iOS依存派生物の私有バイナリキャッシュへの書き出しと復元には`packaging/ios/scripts/publish-nix-cache.sh`および`restore-nix-cache.sh`を使用する。既定の保存先は`build-ios/nix-binary-cache`であり、`KRITA_IOS_NIX_CACHE_URI`と`KRITA_IOS_NIX_CACHE_SIGNING_KEY`でリモートキャッシュを指定できる。なお`packaging/ios/scripts/bootstrap-ios-dependencies.sh --confirm-pinning-complete`は古いGCルートを解放してNixストア全体のガベージコレクションを実行した後に全依存を再構築する専用スクリプトであるため、全レシピをコミットし削除範囲を確認した保守作業時にのみ使用する。

### 再構築の範囲

Nixでは派生物の入力ハッシュによって再ビルドの有無が決まるため、不要なファイルが入力に含まれると無関係な編集のたびにLinuxで約100分、Windowsで約85分かかる本体コンパイルが再実行されてしまう。これを防ぐため、派生物を各プラットフォームで次の4区分に分離している。

| 区分 | 内容 | 入力に含めるもの |
| --- | --- | --- |
| コンパイル | 本体コードをコンパイルする`librepaint-*-unwrapped`、`librepaint-android-native`、`krita-ios-app` | `nix/build-source.json`の許可リストで抽出したソースと依存派生物 |
| パッケージ化 | コンパイル済み出力からAppImage、ZIP、インストーラー、APK／AAB、`.app`、IPAを組み立てる派生物 | コンパイル出力と各プラットフォームのパッケージング定義 |
| 依存 | Qt、KDE Frameworks、各種コーデックなどの外部ライブラリー派生物 | 依存のNix式と`flake.lock`のみとし、本体ソースは一切含めない |
| 開発シェル | `nix develop`が読み込む環境 | 依存定義と検査ツールのみとし、本体ソースは一切含めない |

コンパイル入力の正本は`nix/build-source.json`の許可リストであり、全プラットフォーム共通で`3rdparty_vendor`、`CMakeLists.txt`、`COPYING*`、`LICENSES`、`cmake`、`krita`、`libs`、`pics`、`plugins`、`po`、`qmlmodules`、`sdk`だけを含め、`tests`、`autotests`、`benchmarks`という名前のディレクトリーはすべて除外している。そこへプラットフォーム別の追加ファイルとしてmacOSに`packaging/macos/LibrePaint.icns`、iOSにCMakeがインストールする`packaging/ios/manifests`と`packaging/ios/notices`の権利表示と`packaging/ios/app-install.cmake.in`だけを加える。製品コンパイルが参照する新しいトップレベルパスを追加する際は、`nix/build-source.json`と`scripts/rebuild-scope.json`の双方を更新する。

以下の表は`scripts/rebuild-scope.json`から`python3 scripts/check-rebuild-scope.py --render-table`で自動生成される再構築範囲の一覧である。検査用の`governance`派生物だけは全編集で変化するため表から除いている。

<!-- rebuild-scope:begin -->
| 編集の種類 | 代表の編集 | 再構築される派生物 |
| --- | --- | --- |
| Krita本体のソース | `libs/image/kis_image.cc` | 全プラットフォームのコンパイル、全プラットフォームのパッケージ化 |
| テストのヘッダー | `sdk/tests/simpletest.h` | なし |
| テストのコード | `libs/resources/ui/tests/TestResourceUiContract.cpp` | なし |
| テストのCMake定義 | `libs/image/tests/CMakeLists.txt` | なし |
| ベンチマーク | `benchmarks/kis_stroke_benchmark.cpp` | なし |
| 文書 | `docs/architecture/DEVELOPMENT.md` | なし |
| README | `README.md` | なし |
| リポジトリー管理の道具 | `scripts/verify-quick` | なし |
| scripts/の新しいファイル | `scripts/rebuild-scope-probe.sh` | なし |
| リポジトリー直下の新しいファイル | `rebuild-scope-probe.txt` | なし |
| CMakeのプリセット | `CMakePresets.json` | なし |
| 整形の設定 | `.clang-format` | なし |
| flake.nixのコメント | `flake.nix` | なし |
| macOSの配備の道具 | `packaging/macos/macos-deploy.py` | macOSのパッケージ化 |
| Androidの試験実行器 | `packaging/android/testrunner/CMakeLists.txt` | なし |
| iOSの構築と配備の道具 | `packaging/ios/scripts/build-smoke.sh` | なし |
| iOSのアプリのインストールスクリプト | `packaging/ios/app-install.cmake.in` | iOSのコンパイル、iOSのパッケージ化 |
| AndroidのAPKの定義 | `packaging/android/apk/build.gradle` | Androidのパッケージ化 |
| AndroidのAPKとAABを組み立てるスクリプト | `packaging/android/package-product` | Androidのパッケージ化 |
| Windowsのインストーラーの定義 | `packaging/windows/installer/installer_krita.nsi` | なし |
| iOSが同梱する権利表示 | `packaging/ios/manifests/non-code-licenses.md` | iOSのコンパイル、iOSのパッケージ化 |
| iOSのアプリの検査スクリプト | `packaging/ios/scripts/audit-static-dependency-resources.py` | iOSのパッケージ化 |
| AppImageの検査 | `scripts/platform/audit-linux-appimage.py` | Linuxのパッケージ化 |
| AppImageのRPATH整理 | `scripts/platform/clean-appimage-rpaths.py` | Linuxのパッケージ化 |
| Windowsの配布物の検査 | `scripts/platform/audit-windows-package.py` | Windowsのパッケージ化 |
| Androidの配布物の検査 | `scripts/platform/audit-android-package` | Androidのパッケージ化 |
| AppImageの組み立ての定義 | `nix/linux/appimage.nix` | Linuxのパッケージ化 |
| WindowsのZIPの組み立ての定義 | `nix/windows/default.nix` | Windowsのパッケージ化 |
| AndroidのAPKの組み立ての定義 | `nix/android/default.nix` | Androidのパッケージ化 |
| iOSのIPAの組み立ての定義 | `nix/ios/ipa.nix` | iOSのパッケージ化 |
| macOSのバンドルの組み立ての定義 | `nix/macos/bundle-tools.nix` | macOSのパッケージ化、macOSの開発シェル |
| Linuxのコンパイルの定義 | `nix/linux/krita.nix` | Linuxのコンパイル、Linuxのパッケージ化 |
| macOSのコンパイルの定義 | `nix/macos/krita.nix` | macOSのコンパイル、macOSのパッケージ化 |
| Linuxの開発シェルの定義 | `nix/linux/default.nix` | Linuxの開発シェル |
| テストのディレクトリーの新しいファイル | `libs/image/tests/rebuild_scope_probe.cpp` | なし |
| リポジトリー直下の新しいディレクトリー | `rebuild-scope-probe/probe.txt` | なし |
| 内容の変わらないコミット（コミットの識別子と日時だけが違う） | なし | なし |
<!-- rebuild-scope:end -->

`libs/macosutils`や`krita/data`・`po`・`pics`の変更が全プラットフォームのコンパイル入力に含まれる点は現在の派生物境界によるものであり、さらなる分離は[Issue #119](https://github.com/serika12345/librepaint/issues/119)で扱う。

増分ビルドとNixビルドの入力・構成の乖離を防ぐため、次の5つの検査スクリプトを整備している。

```sh
python3 scripts/check-build-inputs.py
python3 scripts/check-build-configuration.py
python3 scripts/check-test-gating.py
python3 scripts/check-test-gating.py --configure
python3 scripts/check-rebuild-scope.py
```

- `check-build-inputs.py`：各OSの増分ビルド木から実際にコンパイラーやCMakeが参照した全ファイルを収集し、`nix/build-source.json`からの漏れやGit未追跡ファイルの混入を検出する。
- `check-build-configuration.py`：linux、windows、android、android-x86_64、macos、iosの増分ビルド木のCMake解決結果と`nix/build-configuration/<OS>.json`に記録されたNixビルドの設定を比較し、`expected-differences.json`に理由付きで登録された項目以外の差異を拒否する。構築木がないプラットフォームと、CMakeの入力より古い構築木は比較の対象外として報告される。`CMakePresets.json`はプリセットで構成するlinuxとmacosの構築木だけの入力として扱われる。`--require <OS>`を指定するとそのプラットフォームの構築木がないことや古いことも失敗になる。各プラットフォームの増分構築のスクリプトでは、構築木を構成または構築するたびに`--platform <OS> --build-tree <構築木> --require <OS>`でその構築木が照合され、差異があれば構築が失敗する。照合では構築木のファイルが読まれるだけで、1回は1秒未満で終わる。CMakeオプションや依存を変更した際は、`--update`で記録を更新する。linux、windows、androidの記録はLinuxで、macos、iosの記録はmacOSで更新できる。`verify`では`--nix`により実際のNix評価結果との一致を検証する。
- `check-test-gating.py`：`BUILD_TESTING=OFF`時にテストディレクトリーが参照されないことを静的検査し、`--configure`指定時は絞り込み済みソースを実際に`BUILD_TESTING=OFF`でCMake構成して検証する。
- `check-rebuild-scope.py`：`HEAD`上に一時インデックスで代表編集の使い捨てコミットを作って`git+file://`経由でdrvPathの変化を比較し、上の表と一致することをビルドなしで検証する。

### 依存グラフとキャッシュ利用の検査

ビルドを実行する前に、派生物グラフだけから依存バージョンの整合とバイナリキャッシュの利用状況を`scripts/platform/check-nix-deps.py`で検査できる。規則と上限値の正本は`nix/dependency-policy.json`である。

```sh
python3 scripts/platform/check-nix-deps.py --platform all
python3 scripts/platform/check-nix-deps.py --platform windows --json build/nix-deps.json
python3 -m unittest discover -s scripts/tests -p "test_check_nix_deps.py"
```

`--platform`には`linux`、`macos`、`windows`、`android`、`ios`、または既定値の`all`を指定する。`--save-graph`と`--graph-dir`で派生物グラフを、`--save-cache-snapshot`と`--cache-snapshot`でキャッシュ照会結果をファイルへ保存・再利用できる。終了コードは合格が`0`、規則違反が`1`、評価や通信のエラーが`2`である。

`nix/dependency-policy.json`の許可一覧へ構築ホスト側の手元ビルド項目を追加できるのは、キャッシュ外となる理由と将来の除去条件を明示できる場合に限られる。`local_build_limits`にはプラットフォーム別の`target`および`host`手元ビルド件数の上限を定めており、上限を超えた場合は原則として不要機能を削って依存を減らす。機能追加に伴い上限引き上げが不可欠な場合は、先に[`DEPENDENCIES.md`](DEPENDENCIES.md)へ根拠を追記し、[`DECISIONS.md`](../perf/DECISIONS.md)へ判断理由を記録してから上限値を更新する。逆に依存削減で件数が減った際は上限値も新しい件数へ引き下げる。

### Ninja依存データベースの修復

ビルド中断などにより`premature end of file; recovering`の警告が出て未変更ターゲットが毎回再ビルドされる状態になった場合は、ビルドを止めて`.ninja_deps`と`.ninja_log`の控えを取った上で`ninja -t recompact`を実行する。

```sh
cp -p build/tdd-macos/.ninja_deps build/tdd-macos/.ninja_deps.backup
cp -p build/tdd-macos/.ninja_log build/tdd-macos/.ninja_log.backup
./scripts/run-shared-test-env ninja -C build/tdd-macos -t recompact
```

再圧縮後に対象を1回ビルドして不足していた依存記録を再生成し、直後の再実行で`ninja: no work to do.`となることを確認する。

### 設計文書とアーキテクチャ図の保守

| 情報の種類 | 正本 |
| --- | --- |
| 全OSの環境構築、ビルド、検証、配備、保守手順 | 本書`docs/architecture/DEVELOPMENT.md` |
| モジュールの責務境界、依存方向、実行経路、調査の起点 | [アーキテクチャガイド](README.md) |
| 個別課題の目的、対象範囲、完了条件、検証結果 | [GitHub Issues](https://github.com/serika12345/librepaint/issues) |
| 作業の優先順位と進行状態 | [GitHub Projects](https://github.com/users/serika12345/projects/2) |
| コーディングエージェントの動作契約 | [AGENTS.md](../../AGENTS.md) |
| 同梱資産の範囲とライセンス根拠 | [iOS非コード資産の境界文書](../ios/non-code-assets.md)および`packaging/ios/`の各目録 |

操作手順が変わったときは本書の該当節を同時に更新する。固定バージョン番号とライセンス目録はそれぞれの定義ファイルを正本とし、文書からはリンクで参照する。

`docs/architecture/*.d2`の図ソースを編集した場合は`docs`シェル環境でSVGを再生成し、Markdownからの表示と設計との一致を確認する。

```sh
scripts/docs/render-architecture.sh
```

## Issueによる作業管理

GitHub IssuesおよびProjectsには、公開可能な製品仕様、設計根拠、一般化された再現・検証手順だけを記録する。秘密鍵や認証情報の保管場所、個人のローカルパス、手元のホスト名や機器の稼働予定、ローカルストレージの棚卸し情報は、秘密値そのものを含んでいなくても公開文書やIssueへ書き込まない。なおコーディングエージェントによるIssueの起票・編集・クローズおよびブランチ運用の権限境界は[AGENTS.md](../../AGENTS.md)の定めに従う。

作業を始める際はProjects上の進行中タスクと優先順を確認し、対象Issueの本文、親子関係、依存関係、直近の検証記録を現在のソースツリーと照合する。

```sh
git status --short --branch
gh project item-list 2 --owner serika12345
gh issue list --repo serika12345/librepaint --state open
gh issue view <issue番号> --repo serika12345/librepaint --comments
```

新規起票の前には既存Issueを検索して同一目的の課題をまとめ、大きな課題は完了判定が可能な子Issueへ分割する。起票テンプレートは`.github/ISSUE_TEMPLATE/work.yml`で管理しており、各Issueには目的、観測可能な結果、対象パス、構造移動がある場合の移動元と移動先、完了条件、プラットフォーム別の検証方法、停止条件を単独で理解できる文面で記載する。

## 責務単位の並列実装

複数の変更を並行して進める場合は、1名の統合担当と最大3名の実装担当へ分割し、公開ヘッダー、実装ファイル、テスト、`CMakeLists.txt`、生成物の変更範囲が互いに重ならないよう事前に割り当てる。統合担当が`AGENTS.md`、アーキテクチャ文書、共有生成物の更新を受け持ち、同一の基準コミットから各担当の作業範囲票を作成する。

```text
担当識別子・基準コミット・作業ツリーパス:
目的と観測する振る舞い:
変更を許可するパスと公開API識別子:
担当CMakeターゲットと近傍の既存契約テスト:
対象プラットフォーム:
ビルド実行状態: waiting | granted
引渡し形式: uncommitted | transport-commit
統合順序と停止条件:
```

専用の作業ツリーは本書の「作業ツリーの作成と片付け」の手順に従い、必ず`scripts/new-worktree.py`を用いてリポジトリ外へ作成する。

```sh
scripts/new-worktree.py <担当識別子> \
  --purpose "<作業の目的>" \
  --new-branch "work/<担当識別子>"
```

各作業ツリーでは独立したNinja構築ディレクトリーを使用し、`./scripts/run-shared-test-env`経由でビルドとテストを実行する。コンパイラーキャッシュは「増分構築」の節のとおり全作業ツリーで共有される。

```sh
./scripts/run-shared-test-env ./scripts/run-test <target> [ctest-regex]
```

許可されたパスや公開APIを越える変更、他担当とのファイル競合、仕様上の曖昧さが見つかった時点でその担当作業を止めて統合担当と調整する。各担当からの引き渡し時には、基準コミット、変更パス、保証する振る舞いと契約テスト、変更前後のビルドコマンド数、CTestおよび`verify-quick`の結果、未検証プラットフォームと残存リスクを記録する。

統合担当は1件ずつ変更範囲の非重複を確認して取り込み、設計文書と開発手順を同期させた上で対象CTestと`verify-quick`を再実行する。統合と検証が完了し不要になった作業ツリーは、未コミット変更がないことを確認した上で`scripts/worktree-gc.py --apply`により作業ツリー、台帳項目、状態ディレクトリーをまとめて回収する。
