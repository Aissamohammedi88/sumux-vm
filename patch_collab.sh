cat << 'EOF' > ~/patch_collab.sh
#!/usr/bin/env bash
set -euo pipefail

THEIA_DIR="$HOME/sumuxVM/theia"

echo "== 1/3 Patch de @theia/collaboration =="
python3 - << 'PY'
import glob

files = glob.glob('/home/nexus/sumuxVM/theia/**/collaboration-instance.ts', recursive=True)
for path in files:
    with open(path, "r") as f:
        content = f.read()
    if "new OpenCollaborationYjsProvider(connection," in content:
        content = content.replace("new OpenCollaborationYjsProvider(connection,", "new OpenCollaborationYjsProvider(connection as any,")
        with open(path, "w") as f:
            f.write(content)
        print(f"  [ok] Patch appliqué sur : {path}")
PY

echo "== 2/3 Reprise de la compilation des paquets restants =="
cd "$THEIA_DIR"
yarn compile

echo "== 3/3 Build final et lancement de Theia =="
cd "$THEIA_DIR/examples/browser"
yarn build
yarn start "$HOME/sumuxVM/workspace" --hostname 0.0.0.0 --port 3000
EOF

chmod +x ~/patch_collab.sh && ~/patch_collab.sh
