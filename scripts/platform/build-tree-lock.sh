# Serialize the operations on one Ninja build tree.
#
# Ninja does not lock its build tree: two runs in the same tree build the same
# targets twice and race on .ninja_log and .ninja_deps, after which unchanged
# targets build again.  lock_build_tree starts hold-build-lock.py, which takes
# an exclusive lock on "<tree>.lock" and keeps it until the calling script has
# exited; an exec keeps the process and therefore the lock.  A second
# operation on the same tree waits for the first.  A nested script that locks
# the same tree again continues without waiting.
#
# Source this file from Bash 4.1 or later.

librepaint_build_lock_holder="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/hold-build-lock.py"

lock_build_tree() {
    local tree="${1%/}"
    local lock_directory lock_path status_fd status=""

    mkdir -p -- "$(dirname -- "$tree")"
    lock_directory="$(cd -P -- "$(dirname -- "$tree")" && pwd)"
    lock_path="$lock_directory/$(basename -- "$tree").lock"
    case ":${LIBREPAINT_HELD_BUILD_LOCKS:-}:" in
        *":$lock_path:"*) return 0 ;;
    esac

    # The holder keeps neither standard error nor any other pipe of this
    # script, so a caller that reads the output of this script to the end
    # does not wait for the holder.
    exec {status_fd}< <(exec python3 "$librepaint_build_lock_holder" \
        "$lock_path" "$$" </dev/null 2>/dev/null)
    while read -r -u "$status_fd" status; do
        case "$status" in
            waiting)
                echo "waiting for another operation on the build tree: $lock_path" >&2
                ;;
            *)
                break
                ;;
        esac
    done
    if [[ "$status" != "locked" ]]; then
        echo "cannot lock the build tree: $lock_path${status:+ ($status)}" >&2
        return 1
    fi
    export LIBREPAINT_HELD_BUILD_LOCKS="${LIBREPAINT_HELD_BUILD_LOCKS:+$LIBREPAINT_HELD_BUILD_LOCKS:}$lock_path"
}
