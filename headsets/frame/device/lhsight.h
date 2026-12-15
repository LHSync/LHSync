/* lhsight (Steam Frame): the camera reader lhsyncd runs in a child process (lhsight.c). */
#ifndef LHSYNC_HEADSETS_FRAME_LHSIGHT_H
#define LHSYNC_HEADSETS_FRAME_LHSIGHT_H

/* Writes lines to stdout until XRService or its buffers change; returns the exit status. Reads the cameras in the mask
 * cameras; backups[k]: the camera read instead of camera k when camera k delivers another camera's image, -1 for none.
 * Once it has compared the cameras it reads, before its first F line, it writes "U <cameras read>" ("0,2"). RDIs of a
 * CSID that filter one virtual channel (kernel 7.2: both upper cameras' nodes deliver upper_left's image) it sets apart
 * (csid_vc.h) when a stream starts and once a second, then compares the cameras again. */
int lhsight_main(unsigned cameras, const int backups[4]);

#endif
