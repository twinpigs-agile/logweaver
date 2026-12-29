/* File: tests/client/c_client.c */
/* SPDX-License-Identifier: Apache-2.0 */
#include <logweaver/logger.h>

logweaver_status_t write_from_c(void)
{
    const unsigned char payload[] = {0, 0xff, 1, 0};
    return logweaver_write(LOGWEAVER_SEVERITY_WARNING,
                           "c\0tag", 5, "hello\0world", 11, "bytes", 5,
                           payload, sizeof(payload));
}
