#!/usr/bin/env bash
# Tests for load_github_key in scripts/release.sh (the ssh-agent step at the
# start of every release mode).
#
#   bash scripts/test-release-ssh.sh
#
# Only fake ssh-add and ssh-keygen are used, first on PATH, in front of the
# real ones. The key lives in a throwaway dir under /tmp, and the agent socket
# is a fake path, so no real ~/.ssh and no real agent is touched. The
# release.sh is sourced, so no release step runs.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
RELEASE=$ROOT/scripts/release.sh
PASS=0
FAIL=0
SKIP=0
ok()  { PASS=$((PASS + 1)); printf 'PASS %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1" >&2; }
skip() { SKIP=$((SKIP + 1)); printf 'SKIP %s\n' "$1"; }

BASE=$(mktemp -d /tmp/omaear-sshkey-test.XXXX)
trap 'rm -rf "$BASE"' EXIT
STUB=$BASE/stub
KEYDIR=$BASE/keys
LOG=$BASE/calls
mkdir -p "$STUB" "$KEYDIR"

# Fake ssh-add: logs its arguments. -l answers from STUB_LIST_RC / STUB_LOADED.
cat >"$STUB/ssh-add" <<'EOF2'
#!/bin/bash
printf 'ssh-add %s\n' "$*" >> "$STUB_LOG"
if [[ ${1:-} == -l ]]; then
  rc=${STUB_LIST_RC:-0}
  case $rc in
    0) if [[ ${STUB_LOADED:-0} == 1 ]]; then
         echo "256 ${STUB_FP:-SHA256:stubfingerprint} stub (ED25519)"
       else
         echo "256 SHA256:someotherkey other (ED25519)"
       fi ;;
    1) echo "The agent has no identities." >&2 ;;
    2) echo "Could not open a connection to your authentication agent." >&2 ;;
  esac
  exit "$rc"
fi
if [[ ${1:-} == -t ]]; then
  rc=${STUB_ADD_RC:-0}
  [[ $rc == 0 ]] && echo "Identity added: $3"
  exit "$rc"
fi
exit 0
EOF2

# Fake ssh-keygen: -lf prints the stub fingerprint. Anything else is refused.
cat >"$STUB/ssh-keygen" <<'EOF2'
#!/bin/bash
printf 'ssh-keygen %s\n' "$*" >> "$STUB_LOG"
if [[ ${1:-} == -lf ]]; then
  [[ -f ${2:-} ]] || { echo "missing $2" >&2; exit 1; }
  echo "256 ${STUB_FP:-SHA256:stubfingerprint} stub (ED25519)"
  exit 0
fi
echo "stub ssh-keygen: unexpected $*" >&2
exit 99
EOF2
chmod +x "$STUB/ssh-add" "$STUB/ssh-keygen"

printf 'stub private key\n' >"$KEYDIR/id_ed25519"
printf 'stub public key\n' >"$KEYDIR/id_ed25519.pub"

# Source release.sh: defines load_github_key and returns before parsing args.
# shellcheck source=scripts/release.sh
source "$RELEASE"
declare -F load_github_key >/dev/null || { echo "load_github_key not defined after sourcing" >&2; exit 1; }

# run_case NAME: run load_github_key in a subshell with the stubs in front.
# The case sets STUB_* and SSH_AUTH_SOCK / GIT_SSH_COMMAND beforehand.
OUT=
RC=0
GITSSH_AFTER=
run_case() {
  rm -f "$LOG"
  RC=0
  OUT=$(
    export PATH="$STUB:$PATH" STUB_LOG=$LOG
    export OMAEAR_RELEASE_SSH_KEY=${CASE_KEY:-$KEYDIR/id_ed25519}
    load_github_key
    printf '\n__GIT_SSH_COMMAND__=%s\n' "${GIT_SSH_COMMAND-<unset>}"
  ) || RC=$?
  GITSSH_AFTER=$(printf '%s\n' "$OUT" | sed -n 's/^__GIT_SSH_COMMAND__=//p')
  OUT=$(printf '%s\n' "$OUT" | grep -v '^__GIT_SSH_COMMAND__=' || true)
}

added()   { [[ -f $LOG ]] && grep -q '^ssh-add -t ' "$LOG"; }
listed()  { [[ -f $LOG ]] && grep -q '^ssh-add -l' "$LOG"; }
want_agent="ssh -o IdentityAgent=/tmp/omaear-fake-agent.sock"

# (a) key already loaded: no ssh-add -t, GIT_SSH_COMMAND exported.
export SSH_AUTH_SOCK=/tmp/omaear-fake-agent.sock
unset GIT_SSH_COMMAND
STUB_LIST_RC=0 STUB_LOADED=1 run_case
if [[ $RC == 0 ]] && ! added && [[ $GITSSH_AFTER == "$want_agent" ]]; then
  ok "(a) key already loaded: ssh-add -t not called, GIT_SSH_COMMAND uses the agent"
else
  bad "(a) already loaded: rc=$RC added=$(added && echo yes || echo no) GIT_SSH_COMMAND=$GITSSH_AFTER"
fi

# (b1) SSH_AUTH_SOCK unset: nothing called.
unset SSH_AUTH_SOCK
STUB_LIST_RC=0 STUB_LOADED=0 run_case
if [[ $RC == 0 && ! -f $LOG && $GITSSH_AFTER == "<unset>" ]]; then
  ok "(b) SSH_AUTH_SOCK unset: no ssh-add or ssh-keygen call, GIT_SSH_COMMAND untouched"
else
  bad "(b) sock unset: rc=$RC log=$(cat "$LOG" 2>/dev/null | tr '\n' ';') GIT_SSH_COMMAND=$GITSSH_AFTER"
fi

# (b2) SSH_AUTH_SOCK set but ssh-add -l exits 2: no ssh-add -t.
export SSH_AUTH_SOCK=/tmp/omaear-fake-agent.sock
STUB_LIST_RC=2 STUB_LOADED=0 run_case
if [[ $RC == 0 ]] && listed && ! added && [[ $GITSSH_AFTER == "<unset>" ]] && ! grep -q ssh-keygen "$LOG"; then
  ok "(b) ssh-add -l exit 2 (no agent): no ssh-add -t, GIT_SSH_COMMAND untouched"
else
  bad "(b) list exit 2: rc=$RC log=$(tr '\n' ';' <"$LOG") GIT_SSH_COMMAND=$GITSSH_AFTER"
fi

# (c) agent up (empty, exit 1), key not loaded: ssh-add -t 10m <key> once.
STUB_LIST_RC=1 STUB_LOADED=0 run_case
if [[ $RC == 0 ]] && [[ $(grep -c '^ssh-add -t 10m ' "$LOG") == 1 ]] \
   && grep -qxF "ssh-add -t 10m $KEYDIR/id_ed25519" "$LOG" && [[ $GITSSH_AFTER == "$want_agent" ]]; then
  ok "(c) agent up, key not loaded: ssh-add -t 10m <key> called once, GIT_SSH_COMMAND uses the agent"
else
  bad "(c) not loaded: rc=$RC log=$(tr '\n' ';' <"$LOG") GIT_SSH_COMMAND=$GITSSH_AFTER"
fi

# Agent up with other keys only (exit 0), ours not among them: same as (c).
STUB_LIST_RC=0 STUB_LOADED=0 run_case
if [[ $RC == 0 ]] && [[ $(grep -c '^ssh-add -t 10m ' "$LOG") == 1 ]] && [[ $GITSSH_AFTER == "$want_agent" ]]; then
  ok "(c) agent holds other keys only: ssh-add -t 10m called once"
else
  bad "(c) other keys: rc=$RC log=$(tr '\n' ';' <"$LOG")"
fi

# (d) caller preset GIT_SSH_COMMAND: left exactly as it was, in both loaded cases.
export GIT_SSH_COMMAND="ssh -o BatchMode=yes -i /tmp/caller-key"
STUB_LIST_RC=0 STUB_LOADED=1 run_case
if [[ $RC == 0 ]] && ! added && [[ $GITSSH_AFTER == "ssh -o BatchMode=yes -i /tmp/caller-key" ]]; then
  ok "(d) already loaded, caller preset GIT_SSH_COMMAND: left alone"
else
  bad "(d) preset, already loaded: GIT_SSH_COMMAND=$GITSSH_AFTER"
fi
STUB_LIST_RC=1 STUB_LOADED=0 run_case
if [[ $RC == 0 ]] && added && [[ $GITSSH_AFTER == "ssh -o BatchMode=yes -i /tmp/caller-key" ]]; then
  ok "(d) just added, caller preset GIT_SSH_COMMAND: left alone"
else
  bad "(d) preset, just added: GIT_SSH_COMMAND=$GITSSH_AFTER"
fi
unset GIT_SSH_COMMAND

# Key file missing: short note, nothing added, GIT_SSH_COMMAND untouched.
CASE_KEY=$BASE/nokeys/id_ed25519 STUB_LIST_RC=1 STUB_LOADED=0 run_case
if [[ $RC == 0 ]] && ! added && [[ $OUT == *"ssh key not found"* ]] && [[ $GITSSH_AFTER == "<unset>" ]]; then
  ok "key file missing: skipped with a note"
else
  bad "missing key: rc=$RC out=$OUT GIT_SSH_COMMAND=$GITSSH_AFTER"
fi

# ssh-add -t fails (e.g. no passphrase available): note, not fatal, no export.
STUB_LIST_RC=1 STUB_LOADED=0 STUB_ADD_RC=1 run_case
if [[ $RC == 0 ]] && added && [[ $OUT == *"failed"* ]] && [[ $GITSSH_AFTER == "<unset>" ]]; then
  ok "ssh-add -t fails: note only, not fatal, GIT_SSH_COMMAND untouched"
else
  bad "ssh-add fails: rc=$RC out=$OUT GIT_SSH_COMMAND=$GITSSH_AFTER"
fi

# Missing .pub: no ssh-keygen at all (never on the private key), ssh-add -t 10m
# once, GIT_SSH_COMMAND uses the agent. Same when the .pub exists but cannot
# be read (skipped when running as root, who can read mode-000 files).
NOPUB=$BASE/nopub
mkdir -p "$NOPUB"
printf 'stub private key\n' >"$NOPUB/id_ed25519"
CASE_KEY=$NOPUB/id_ed25519 STUB_LIST_RC=0 STUB_LOADED=1 run_case
if [[ $RC == 0 ]] && ! grep -q '^ssh-keygen' "$LOG" && [[ $(grep -c '^ssh-add -t 10m ' "$LOG") == 1 ]] \
   && grep -qxF "ssh-add -t 10m $NOPUB/id_ed25519" "$LOG" && [[ $GITSSH_AFTER == "$want_agent" ]]; then
  ok "missing .pub: no ssh-keygen call, ssh-add -t 10m <key> called once, GIT_SSH_COMMAND uses the agent"
else
  bad "missing .pub: rc=$RC log=$(tr '\n' ';' <"$LOG") GIT_SSH_COMMAND=$GITSSH_AFTER"
fi
printf 'stub public key\n' >"$NOPUB/id_ed25519.pub"
chmod 000 "$NOPUB/id_ed25519.pub"
if [[ -r $NOPUB/id_ed25519.pub ]]; then
  skip "unreadable .pub (this user can read mode-000 files)"
else
  CASE_KEY=$NOPUB/id_ed25519 STUB_LIST_RC=0 STUB_LOADED=1 run_case
  if [[ $RC == 0 ]] && ! grep -q '^ssh-keygen' "$LOG" && [[ $(grep -c '^ssh-add -t 10m ' "$LOG") == 1 ]] \
     && [[ $GITSSH_AFTER == "$want_agent" ]]; then
    ok "unreadable .pub: no ssh-keygen call, ssh-add -t 10m <key> called once, GIT_SSH_COMMAND uses the agent"
  else
    bad "unreadable .pub: rc=$RC log=$(tr '\n' ';' <"$LOG") GIT_SSH_COMMAND=$GITSSH_AFTER"
  fi
fi
chmod 600 "$NOPUB/id_ed25519.pub"

# .pub present: ssh-keygen -lf is only ever given the .pub, never the private key.
STUB_LIST_RC=0 STUB_LOADED=1 run_case
if grep -qxF "ssh-keygen -lf $KEYDIR/id_ed25519.pub" "$LOG" && ! grep '^ssh-keygen' "$LOG" | grep -vxF "ssh-keygen -lf $KEYDIR/id_ed25519.pub" >/dev/null; then
  ok ".pub present: ssh-keygen -lf only on the .pub"
else
  bad "ssh-keygen calls: $(grep '^ssh-keygen' "$LOG" | tr '\n' ';')"
fi
if grep -nE 'ssh-keygen[^#]*"\$key"' "$RELEASE" >/dev/null; then
  bad "release.sh runs ssh-keygen on the private key"
else
  ok "release.sh never runs ssh-keygen on the private key"
fi

# Order in release.sh: source guard < main-flow 'load_github_key' call <
# preflight's first 'git ls-remote'.
guard_ln=$(grep -nF 'if [[ ${BASH_SOURCE[0]} != "$0" ]]; then' "$RELEASE" | cut -d: -f1)
call_ln=$(grep -n '^load_github_key$' "$RELEASE" | cut -d: -f1)
pf_ln=$(grep -n '^preflight() {' "$RELEASE" | cut -d: -f1)
ls_ln=
if [[ -n $pf_ln ]]; then
  ls_ln=$(awk -v s="$pf_ln" 'NR > s && /git ls-remote/ && $0 !~ /^[[:space:]]*#/ { print NR; exit }' "$RELEASE")
fi
if [[ $(printf '%s\n' "$guard_ln" | wc -l) == 1 && $(printf '%s\n' "$call_ln" | wc -l) == 1 ]] \
   && [[ -n $guard_ln && -n $call_ln && -n $ls_ln ]] \
   && (( guard_ln < call_ln && call_ln < ls_ln )); then
  ok "order: source guard (line $guard_ln) < load_github_key call (line $call_ln) < preflight's first git ls-remote (line $ls_ln)"
else
  bad "order: guard=${guard_ln:-?} call=${call_ln:-?} first ls-remote in preflight=${ls_ln:-?}"
fi

# Default key path is $HOME/.ssh/id_ed25519 (static check; HOME is not changed).
if grep -qF 'local key=${OMAEAR_RELEASE_SSH_KEY:-$HOME/.ssh/id_ed25519}' "$RELEASE"; then
  ok "default key path is \$HOME/.ssh/id_ed25519"
else
  bad "default key path is not \$HOME/.ssh/id_ed25519"
fi

printf '\n%d passed, %d failed, %d skipped\n' "$PASS" "$FAIL" "$SKIP"
[[ $FAIL == 0 ]]
