#ifndef JOS_KERN_SMPTEST_H
#define JOS_KERN_SMPTEST_H

#ifndef SMP_TESTS
#define SMP_TESTS 1
#endif

#ifndef SMPTEST_QEMU_EXIT
#define SMPTEST_QEMU_EXIT 0
#endif

void smptest_start(void);

#endif
