#!/bin/sh
# Host tests for the HdmiSync firmware code (needs Docker). Run from anywhere.
cd "$(dirname "$0")/.." || exit 1
MSYS_NO_PATHCONV=1 docker run --rm -v "$(pwd -W 2>/dev/null || pwd):/src" -w /src gcc:13 sh -c \
  "gcc -std=c99 -Wall -Wextra -Werror -Ifw/src fw/tests/test_hdmisync_map.c fw/src/hdmisync_map.c -lm -o /tmp/t && /tmp/t &&
   gcc -std=c99 -Wall -Wextra -Werror -Ifw/src fw/tests/test_ha_light.c fw/src/ha_light.c -o /tmp/h && /tmp/h"
