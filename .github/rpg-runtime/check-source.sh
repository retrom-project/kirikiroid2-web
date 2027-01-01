#!/usr/bin/env bash
set -euo pipefail

python3 .github/rpg-runtime/verify-source.py
python3 -m unittest discover -s tools/xp3 -p 'test_*.py'
python3 .github/rpg-runtime/test-bookmark-bridge.py
python3 .github/rpg-runtime/test-game-save-observer.py
python3 .github/rpg-runtime/test-native-exit.py
python3 .github/rpg-runtime/test-web-write-cache.py
node tests/web/host_game_save_notification.test.mjs
node tests/web/web_confirm.test.mjs
node --check platforms/web/confirm-dialog.js
python3 .github/rpg-runtime/test-display-monitors.py
python3 .github/rpg-runtime/test-window-placement.py
python3 .github/rpg-runtime/test-window-metrics.py
python3 .github/rpg-runtime/test-plugin-module-name.py
python3 .github/rpg-runtime/test-host-resource-overlay.py
python3 .github/rpg-runtime/test-host-text-hook.py
python3 .github/rpg-runtime/test-web-psb-header.py
python3 .github/rpg-runtime/test-web-psb-shared-cache.py
python3 .github/rpg-runtime/test-font-candidates.py
python3 .github/rpg-runtime/test-font-sc-coverage.py
python3 .github/rpg-runtime/test-font-discovery.py
python3 .github/rpg-runtime/test-font-baseline.py
python3 .github/rpg-runtime/test-font-cell-height.py
python3 .github/rpg-runtime/test-window-presentation.py
python3 .github/rpg-runtime/test-web-key-mapping.py
python3 .github/rpg-runtime/test-web-jspi-guard.py
node tests/web/shell_save_space.test.mjs
python3 .github/rpg-runtime/test-image-header-sniff.py
python3 .github/rpg-runtime/test-render-flip.py
python3 .github/rpg-runtime/test-const-alpha-blend-hda.py
python3 .github/rpg-runtime/test-software-quad-clip.py
python3 .github/rpg-runtime/test-layered-window.py
python3 .github/rpg-runtime/test-sqlite.py
node tests/web/sqlite_vlfs_publish.test.mjs
python3 .github/rpg-runtime/test-pthread-futex.py
node tests/web/pthread_jspi.test.mjs
node tests/web/jspi_mainloop_scheduler.test.mjs
node tests/web/webgl_state_cache.test.mjs
python3 .github/rpg-runtime/test-simd-visual.py
node .github/rpg-runtime/test-vlfs.mjs
python3 .github/rpg-runtime/test-release-assets.py
