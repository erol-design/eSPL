/* Check level symbol (METHOD/README.md section 1.11, Docs/CHECK_LEVEL.md).
 * The library defines the symbol of the SPL_CHECK_LEVEL it was built with (spl_check_level_full /
 * spl_check_level_fast). Every other translation unit of the application and of the library asks
 * for the symbol of its own level through spl_check.h; when the levels differ the link stops with
 * "undefined symbol". Add this file to every target project together with the library. */
#define SPL_LIBRARY_BUILD 1
/* The one unit that defines the symbol: it creates no reference itself (spl_check.h). */
#define SPL_CHECK_LEVEL_DEFINER 1
#include "m460_status.h"

SPL_CHECK_LEVEL_EXPORT const unsigned char SPL_CHECK_LEVEL_SYMBOL = (unsigned char)SPL_CHECK_LEVEL;
