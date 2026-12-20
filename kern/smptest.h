/* Synthetic SMP tests.  They run as an ordinary kernel thread after the APs
 * have been started.  The output is intentionally line-oriented so that the
 * host-side runner can grep for the RESULT line. */
#ifndef JOS_KERN_SMPTEST_H
#define JOS_KERN_SMPTEST_H

#ifndef SMP_TESTS
#define SMP_TESTS 1
#endif

/* Set to 1 to write the QEMU isa-debug-exit port after the tests, so that a
 * CI-style run terminates with a meaningful exit status. */
#ifndef SMPTEST_QEMU_EXIT
#define SMPTEST_QEMU_EXIT 0
#endif

void smptest_start(void);

#endif /* !JOS_KERN_SMPTEST_H */
