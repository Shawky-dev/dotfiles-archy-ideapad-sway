#!/bin/bash
# focus-follow.sh - event-driven version (instant switching)

OBS_HOST="localhost"
OBS_PORT="4455"
OBS_PASSWORD=""
SCENE_MONITOR_1="Monitor1"
SCENE_MONITOR_2="Monitor2"
BLOCK_SCENE="Block"

# obs_request <type> [scene]: one obs-websocket request; prints the scene name if the answer has one
obs_request() {
    python3 - "$OBS_HOST" "$OBS_PORT" "$OBS_PASSWORD" "$@" <<'PYEOF'
import websocket, json, hashlib, base64, sys

host, port, password, request, *scene = sys.argv[1:]

ws = websocket.WebSocket()
ws.connect(f"ws://{host}:{port}")

hello = json.loads(ws.recv())
if "authentication" in hello["d"]:
    challenge = hello["d"]["authentication"]["challenge"]
    salt = hello["d"]["authentication"]["salt"]
    secret = base64.b64encode(
        hashlib.sha256((password + salt).encode()).digest()
    ).decode()
    auth = base64.b64encode(
        hashlib.sha256((secret + challenge).encode()).digest()
    ).decode()
else:
    auth = ""

ws.send(json.dumps({
    "op": 1,
    "d": {"rpcVersion": 1, "authentication": auth, "eventSubscriptions": 0}
}))
ws.recv()

ws.send(json.dumps({
    "op": 6,
    "d": {
        "requestType": request,
        "requestId": "1",
        "requestData": {"sceneName": scene[0]} if scene else {}
    }
}))
data = json.loads(ws.recv())["d"].get("responseData") or {}
ws.close()
if "sceneName" in data:
    print(data["sceneName"])
PYEOF
}

# Subscribe to Sway workspace focus events — fires instantly on change
swaymsg -t subscribe -m '["workspace"]' | while read -r event; do
    # Check if OBS is currently on the Block scene — if so, do nothing
    CURRENT_SCENE=$(obs_request GetCurrentProgramScene)
    if [ "$CURRENT_SCENE" = "$BLOCK_SCENE" ]; then
        echo "Blocked: OBS is on '$BLOCK_SCENE', skipping switch"
        continue
    fi

    OUTPUT=$(swaymsg -t get_workspaces -r | jq -r '.[] | select(.focused) | .output')
    echo "Monitor: $OUTPUT"
    if [[ "$OUTPUT" == eDP* ]]; then
        obs_request SetCurrentProgramScene "$SCENE_MONITOR_1"
    elif [[ "$OUTPUT" == HDMI* ]]; then
        obs_request SetCurrentProgramScene "$SCENE_MONITOR_2"
    fi
done
