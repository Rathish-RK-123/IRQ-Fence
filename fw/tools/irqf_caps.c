/*
 * irqf_caps.c - irqf-caps: QNX capability report and requirement check.
 *   irqf-caps [-r owned|synth|service]
 * Prints what the SDK declared at compile time and what this process may use
 * at run time. With -r, exits 1 (with the reason) if a component's
 * requirements are not met - the same check the components run at start.
 */
#include <stdio.h>
#include <string.h>
#include "../qnx/irqf_qnx_compat.h"

int main(int argc, char **argv)
{
    irqf_qnx_caps_t c;
    irqf_qnx_caps_probe(&c);
    irqf_qnx_caps_print(&c, stdout);
    if (argc == 3 && strcmp(argv[1], "-r") == 0) {
        uint32_t need = strcmp(argv[2], "owned") == 0 ? IRQF_QNEED_OWNED :
                        strcmp(argv[2], "synth") == 0 ? IRQF_QNEED_SYNTH :
                        strcmp(argv[2], "service") == 0 ? IRQF_QNEED_SERVICE : 0u;
        if (need == 0u) {
            fprintf(stderr, "irqf-caps: -r owned|synth|service\n");
            return 2;
        }
        char why[256];
        if (!irqf_qnx_require(&c, need, why, sizeof why)) {
            printf("requirement '%s': NOT MET (%s)\n", argv[2], why);
            return 1;
        }
        printf("requirement '%s': met\n", argv[2]);
    }
    return 0;
}
