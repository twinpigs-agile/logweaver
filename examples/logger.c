/* File: examples/logger.c */
/* SPDX-License-Identifier: Apache-2.0 */
#include <logweaver/logger.h>

int main(void)
{
    const char tag[] = "example";
    const char message[] = "Packet received";
    const char format[] = "application/octet-stream";
    const unsigned char packet[] = {0, 1, 0, 255};

    if (logweaver_initialize() != LOGWEAVER_OK)
        return 1;
    const logweaver_status_t status = logweaver_write(
        LOGWEAVER_SEVERITY_INFO, tag, sizeof(tag) - 1, message, sizeof(message) - 1,
        format, sizeof(format) - 1, packet, sizeof(packet));
    return status == LOGWEAVER_OK ? 0 : 1;
}
