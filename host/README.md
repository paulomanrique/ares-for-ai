# ares headless host

`ares-probe` is a proof binary for the headless ares host.

Mega Drive and 32X cartridges do not need external firmware. Mega CD and 32X CD
sessions require a Mega CD BIOS image:

```sh
ares-probe --system mcd --bios /path/to/megacd-bios.bin --rom /path/to/game.cue --frames 60
ares-probe --system 32xcd --bios /path/to/megacd-bios.bin --rom /path/to/game.cue --frames 60
```
