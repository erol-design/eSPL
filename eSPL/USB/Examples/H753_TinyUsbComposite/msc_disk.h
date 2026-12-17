/* RAM disk of the composite example (MSC, one LUN): 64 KB FAT12 volume built at startup, lost at power-off.
 * msc_disk.c provides the tud_msc_* callbacks; the application provides app_status_text() for the live STATUS.TXT file. */
#ifndef MSC_DISK_H
#define MSC_DISK_H

#include <stdint.h>

#define MSC_DISK_SECTOR_SIZE  512U
#define MSC_DISK_SECTOR_COUNT 128U /* 64 KB */

typedef struct
{
    uint32_t read_bytes;   /* bytes returned by READ10 */
    uint32_t write_bytes;  /* bytes accepted by WRITE10 */
    uint32_t range_errors; /* READ10 / WRITE10 outside the disk (refused) */
    uint32_t scsi_refused; /* unsupported SCSI commands (ILLEGAL REQUEST) */
} msc_disk_stats_t;

/* Formats the RAM disk (boot sector, FAT, root directory, README.TXT, STATUS.TXT). Called once before tusb_init. */
void msc_disk_init(void);

/* The medium is present again after an eject (called from tud_mount_cb: a new enumeration loads it). */
void msc_disk_reload(void);

/* Counters (main loop only: the MSC callbacks run in tud_task). */
const msc_disk_stats_t *msc_disk_stats(void);

/* Provided by the application: writes the live status text (ASCII, at most size - 1 characters, NUL-terminated) and returns
 * its length. Called from the READ10 callback of the STATUS.TXT sector (tud_task context). */
uint32_t app_status_text(char *out, uint32_t size);

#endif /* MSC_DISK_H */
