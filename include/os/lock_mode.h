#ifndef INCLUDE_OS_LOCK_MODE_H_
#define INCLUDE_OS_LOCK_MODE_H_

/* Default preserves the existing screen-lock separation. */
#ifndef SCREEN_LOCK_SPLIT
#define SCREEN_LOCK_SPLIT 1
#endif
#if SCREEN_LOCK_SPLIT != 0 && SCREEN_LOCK_SPLIT != 1
#error "SCREEN_LOCK_SPLIT must be 0 or 1"
#endif

#endif
