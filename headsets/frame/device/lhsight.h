/* lhsight (Steam Frame): the camera reader lhsyncd runs in a child process (lhsight.c). */
#ifndef LHSYNC_HEADSETS_FRAME_LHSIGHT_H
#define LHSYNC_HEADSETS_FRAME_LHSIGHT_H

/* Writes lines to stdout until XRService or its buffers change; returns the exit status. */
int lhsight_main(unsigned cameras);

#endif
