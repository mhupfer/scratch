//#/********************************************************************#
//#                                                                     #
//#                       ██████╗ ███╗   ██╗██╗  ██╗                    #
//#                      ██╔═══██╗████╗  ██║╚██╗██╔╝                    #
//#                      ██║   ██║██╔██╗ ██║ ╚███╔╝                     #
//#                      ██║▄▄ ██║██║╚██╗██║ ██╔██╗                     #
//#                      ╚██████╔╝██║ ╚████║██╔╝ ██╗                    #
//#                       ╚══▀▀═╝ ╚═╝  ╚═══╝╚═╝  ╚═╝                    #
//#                                                                     #
//#/********************************************************************#

#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <stdbool.h>
#include <sys/neutrino.h>
// #include <sys/resmgr.h>
// #include <sys/iofunc.h>
// #include <sys/dispatch.h>
// #include <pthread.h>
// #include <sys/resource.h>
// #include <sys/mman.h>
// #include <time.h>
// #include <assert.h>
#include <fcntl.h>
// #include <sys/memmsg.h>
// #include <sys/procmsg.h>
#include <sys/procfs.h>
//#include <sys/trace.h>
//#include <spawn.h>
#include <devctl.h>
#include <kernel/cpu_aarch64.h>

//build: ntoaarch64-gcc test_pac_mask.c -o test_pac_mask -Wall -g -I $(get_stage_dir)/nto/usr/include -march=armv8.3-a+pauth


#define failed(f, e) fprintf(stderr, "%s:%d: %s() failed: %s\n", __func__, __LINE__, #f, strerror(e))

#define mssleep(t) usleep((t*1000UL))

#if 1
#define PASSED  "\033[92m"
#define FAILED "\033[91m"
#define YELLOW "\033[33m"
#define ENDC  "\033[0m"

#define test_failed {\
    printf(FAILED"Test FAILED"ENDC" at %s, %d\n", __func__, __LINE__);\
    exit(1);\
}
#endif


#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <inttypes.h>

#define PAC_ITERATIONS 4096U
#define TEST_APDA_KEY_LO UINT64_C(0x123456789ABCDEF0)
#define TEST_APDA_KEY_HI UINT64_C(0xFEDCBA9876543210)
#define SCTLR_EL1_ENDA (1UL << 27)

/********************************/
/* sign_pointer                 */
/********************************/
static uint64_t sign_pointer(
    uint64_t ptr,
    uint64_t modifier,
    bool instruction_ptr)
{
    if (instruction_ptr) {
        __asm__ volatile(
            "pacia %0, %1"
            : "+r"(ptr)
            : "r"(modifier)
        );
    } else {
        __asm__ volatile(
            "pacda %0, %1"
            : "+r"(ptr)
            : "r"(modifier)
        );
    }

    return ptr;
}

/********************************/
/* calculate_empirical_pac_mask */
/********************************/
static uint64_t calculate_empirical_pac_mask(bool instruction_ptr)
{
    uint64_t mask = 0;
    uint64_t modifier = UINT64_C(0x123456789ABCDEF0);

    for (unsigned i = 0; i < PAC_ITERATIONS; ++i) {
        /*
         * Keep the address in the lower VA range.
         * Vary the address and modifier to exercise PAC bits.
         */
        uint64_t ptr = (uint64_t)i << 4;

        modifier += UINT64_C(0x9E3779B97F4A7C15);

        uint64_t signed_ptr =
            sign_pointer(ptr, modifier, instruction_ptr);

        /*
         * XOR removes the original address bits.
         * OR accumulates all observed PAC bit positions.
         */
        mask |= signed_ptr ^ ptr;
    }

    return mask;
}


/********************************/
/* empirical_pac_mask           */
/********************************/
uint64_t empirical_pac_mask() {
    uint64_t original_sctlr;
    uint64_t original_key_lo;
    uint64_t original_key_hi;

    if (ThreadCtl(_NTO_TCTL_IO_LEVEL,
                  (void *)_NTO_IO_LEVEL_2) == -1) {
        failed(ThreadCtl, errno);
        return ~0UL;
    }

    InterruptDisable();

   /*
     * 2. Save original register values.
     */
    __asm__ volatile(
        "mrs %0, sctlr_el1"
        : "=r"(original_sctlr)
    );

    __asm__ volatile(
        "mrs %0, apdakeylo_el1"
        : "=r"(original_key_lo)
    );

    __asm__ volatile(
        "mrs %0, apdakeyhi_el1"
        : "=r"(original_key_hi)
    );

    /*
     * 3. Install temporary APDA key.
     */
    uint64_t key_lo = TEST_APDA_KEY_LO;
    uint64_t key_hi = TEST_APDA_KEY_HI;

    __asm__ volatile(
        "msr apdakeylo_el1, %0"
        :
        : "r"(key_lo)
    );

    __asm__ volatile(
        "msr apdakeyhi_el1, %0"
        :
        : "r"(key_hi)
    );

    /*
     * 4. Enable data pointer authentication.
     *
     * Preserve all other SCTLR_EL1 bits.
     */
    uint64_t sctlr = original_sctlr | SCTLR_EL1_ENDA;

    __asm__ volatile(
        "msr sctlr_el1, %0"
        " \n\tisb"
        :
        : "r"(sctlr)
        : "memory"
    );

    // calculate the mask
    uint64_t mask = calculate_empirical_pac_mask(false);

    /*
     * 8. Restore original APDA keys.
     */
    __asm__ volatile(
        "msr apdakeylo_el1, %0"
        :
        : "r"(original_key_lo)
    );

    __asm__ volatile(
        "msr apdakeyhi_el1, %0"
        :
        : "r"(original_key_hi)
    );

    /*
     * 9. Restore original SCTLR_EL1.
     */
    __asm__ volatile(
        "msr sctlr_el1, %0"
        " \n\tisb"
        :
        : "r"(original_sctlr)
        : "memory"
    );

    InterruptEnable();

    return mask;
}


/********************************/
/* main							*/
/********************************/
int main(int argc, char* argv[]) {
    int fd = open("/proc/self/ctl", O_RDONLY);

    if (fd == -1) {
        failed(open, errno);
        return EXIT_FAILURE;
    }

    unsigned tid = 1;

    int res = devctl(fd, DCMD_PROC_CURTHREAD, &tid, sizeof(tid), NULL);

    if (res != EOK) {
        failed(devctl, res);
        return EXIT_FAILURE;
    }
    
    procfs_regset regs = {
        .id = AARCH64_REGSET_PAUTH
    };

    res = devctl(fd, DCMD_PROC_GETREGSET, &regs, sizeof(regs), NULL);

    if (res != EOK) {
        if (res == EINVAL) {
            printf(FAILED"PAC not supported"ENDC"\n");
        } else {
            failed(devctl, res);
        }

        return EXIT_FAILURE;
    }

    close(fd);

    uint64_t imask = calculate_empirical_pac_mask(true);

    uint64_t dmask = empirical_pac_mask(false);

    if (dmask == ~0UL) {
        return EXIT_FAILURE;
    }

    aarch64_pauth_keyset_t *keys = (aarch64_pauth_keyset_t*)&regs.buf;

    printf("Empirical masks i=0x%lx d=0x%lx\n", imask, dmask);
    printf("Calculated masks i=0x%lx d=0x%lx\n", keys->imask, keys->dmask);

    if (imask != keys->imask) {
        test_failed;
    }

    if (dmask != keys->dmask) {
        test_failed;
    }

    printf(PASSED"Test PASS"ENDC"\n");
    return EXIT_SUCCESS;
}
