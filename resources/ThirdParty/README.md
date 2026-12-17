# Third-party libraries

Source code of other projects, under their own licenses. Folders ending in `-espl` contain fixes by Autometry. Only the
source and the documents needed to use it are included.

| Folder | Origin | License | Changes |
|---|---|---|---|
| `fatfs/0.16-espl` | FatFs R0.16 by ChaN (https://elm-chan.org/fsw/ff/), `source` only | FatFs license, BSD-style (`LICENSE.txt`) | Patches 1 and 2 of the author and eSPL fixes, patch level 8 |
| `littlefs/2.11.3` | littlefs v2.11.3 (https://github.com/littlefs-project/littlefs, commit `6cb4e86`), library source and documents, without tests and tools | BSD-3-Clause (`LICENSE.md`) | None. No eSPL driver uses it yet: the application writes the block device functions (`struct lfs_config`) |
| `lwip/2.2.1-espl` | lwIP 2.2.1 (https://savannah.nongnu.org/projects/lwip), `src` only | BSD-3-Clause (`COPYING`) | eSPL patch level 18 |
| `tinyusb/0.21.0-espl` | TinyUSB 0.21.0 (https://github.com/hathach/tinyusb, commit `dae3f9a`), `src` only, device drivers `st/stm32_fsdev` and `synopsys/dwc2` | MIT (`LICENSE`) | eSPL patch level 23 |
