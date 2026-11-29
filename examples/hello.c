/* Sample ELF program for SipisKernel */
#include "sipis_api.h"

int _start(const struct sipis_api *api)
{
    if (api->version != SIPIS_API_VERSION)
        return 1;
    api->print("Hello from an ELF program! 6 * 7 = ");
    api->print_dec(6 * 7);
    api->print("\n");
    return 0;
}
