/* Read-only native A/B smoke test for the flash.resource v2 vectors. */
#include <proto/exec.h>
#include <exec/resident.h>
#include <resources/flash.h>
#include <defines/flash.h>
#include <stdio.h>

int main(void)
{
    APTR FlashBase = OpenResource("flash.resource");
    const struct Resident *r = FindResident("flash.resource");
    struct P4FlashDeployStatus status;
    struct P4FlashDeployImage image = {0};
    UBYTE id[P4FD_ID_BYTES] = {0};

    if (!r || r->rt_Version < FLASH_BOOT_API_VERSION || !FlashBase || FindResident("p4bootctrl.device"))
        return 20;
    if (FlashGetBootStatus(NULL,sizeof(status)) || FlashGetBootStatus(&status,1) ||
        FlashInstallPair(NULL,sizeof(image)) || FlashInstallPair(&image,1) ||
        FlashConfirmBoot(NULL,sizeof(id)) || FlashConfirmBoot(id,1) ||
        !FlashGetBootStatus(&status,sizeof(status)))
        return 20;
    puts("PASS flash.resource v2 status and invalid arguments for all three vectors; p4bootctrl absent");
    return 0;
}
