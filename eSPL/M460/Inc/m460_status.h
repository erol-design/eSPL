/* eSPL M460 (Nuvoton M463/M467) status and version header.
 *
 * Holds only the library version; SPL_Status and the check level macros are the shared
 * definitions of eSPL/Common/Inc (METHOD/README.md section 1.1 and 1.11). Version history:
 * CHANGELOG.md. A "-dev" state is recorded there, not here. */
#ifndef M460_STATUS_H
#define M460_STATUS_H

#define SPL_VERSION_MAJOR 0U
#define SPL_VERSION_MINOR 1U
#define SPL_VERSION_PATCH 0U

#include "../../Common/Inc/spl_status.h"
#include "../../Common/Inc/spl_check.h"

#endif /* M460_STATUS_H */
