#!/usr/bin/env bash
# Share the whole desktop over encrypted VNC (wayvnc, port 5900).
# Usage: vnc.sh on|off|setup    (setup: choose a new password)
# The password and keys live in ~/.config/wayvnc, which is not part of the dotfiles.
set -euo pipefail
dir="${XDG_CONFIG_HOME:-$HOME/.config}/wayvnc"

setup() {
	local pass again
	read -rsp "Choose a VNC password: " pass; echo
	read -rsp "Again: " again; echo
	[[ -n $pass && $pass == "$again" ]] || { echo "Empty or not matching, nothing changed." >&2; exit 1; }
	umask 077
	mkdir -p "$dir"
	[[ -s $dir/rsa_key.pem ]] || ssh-keygen -q -m pem -t rsa -b 4096 -N "" -f "$dir/rsa_key.pem"
	[[ -s $dir/tls_cert.pem ]] || openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
		-days 3650 -subj "/CN=$(uname -n)" -keyout "$dir/tls_key.pem" -out "$dir/tls_cert.pem" 2>/dev/null
	cat > "$dir/config" <<-CONF
		use_relative_paths=true
		address=0.0.0.0
		port=5900
		enable_auth=true
		username=$USER
		password=$pass
		rsa_private_key_file=rsa_key.pem
		private_key_file=tls_key.pem
		certificate_file=tls_cert.pem
	CONF
	echo "Saved. Log in as '$USER' with that password."
}

case "${1:-}" in
	setup) setup ;;
	on)
		pgrep -x wayvnc >/dev/null && { echo "VNC is already on."; exit 0; }
		[[ -s $dir/config ]] || setup
		# whole desktop, and never let a viewer resize the screens
		setsid -f wayvnc --config="$dir/config" --desktop --disable-resizing >"${XDG_RUNTIME_DIR:-/tmp}/wayvnc.log" 2>&1
		sleep 1
		pgrep -x wayvnc >/dev/null || { echo "wayvnc failed to start:" >&2; cat "${XDG_RUNTIME_DIR:-/tmp}/wayvnc.log" >&2; exit 1; }
		echo "VNC is on (port 5900, user '$USER'). Turn it off with vncoff." ;;
	off) pkill -x wayvnc && echo "VNC is off." || echo "VNC wasn't running." ;;
	*) echo "usage: $0 on|off|setup" >&2; exit 1 ;;
esac
