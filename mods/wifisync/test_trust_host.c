/* Host runner for the freestanding identity and trust checks
 * (wifisync_trust_checks.c), as test_checks_host.c is for the core's:
 *
 *   gcc -std=c11 -Wall -Wextra -Werror -O2 -Imods/wifisync -o trust_checks \
 *       mods/wifisync/wifisync_core.c mods/wifisync/wifisync_trust.c \
 *       mods/wifisync/wifisync_trust_checks.c mods/wifisync/test_trust_host.c
 */
#include <stdio.h>

typedef struct ws_check_result {
    const char *name;
    unsigned int pass;
} ws_check_result;

extern ws_check_result g_trust_checks[];
extern unsigned int g_trust_check_count;
extern unsigned int g_trust_check_fail;

int ws_run_trust_checks(void);

int main(void) {
    unsigned int i;
    int failures = ws_run_trust_checks();
    for (i = 0; i < g_trust_check_count; i++)
        printf("%s %s\n", g_trust_checks[i].pass ? "PASS" : "FAIL", g_trust_checks[i].name);
    printf("checks=%u failures=%d\n", g_trust_check_count, failures);
    return failures ? 1 : 0;
}
