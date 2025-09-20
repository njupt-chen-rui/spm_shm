#include "spm_xp_shm.h"
#include "spm_xp_named_metadata.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

int main(void) {
    spm_xp_shm_handle_t* shm = NULL;
    const char* shm_name = "example_named_metadata_shm";
    size_t shm_size = 64 * 1024;
    spm_xp_error_t rc;

    /* ensure no leftover */
    spm_xp_shm_unlink(shm_name);

    /* create shared memory */
    rc = spm_xp_shm_create(&shm, shm_name, shm_size, SPM_XP_FLAG_CREATE_NEW | SPM_XP_FLAG_ZERO_INIT);
    if (rc != SPM_XP_SUCCESS) {
        printf("spm_xp_shm_create failed: %d\n", rc);
        return 1;
    }

    /* initialize metadata region */
    spm_xp_named_metadata_t* meta = NULL;
    rc = spm_xp_named_metadata_init(&meta, shm, "example_meta", 0, 16 * 1024, 4);
    if (rc != SPM_XP_SUCCESS) {
        printf("spm_xp_named_metadata_init failed: %d\n", rc);
        spm_xp_shm_unlink(shm_name);
        return 1;
    }

    /* create an entry */
    const char* name = "greeting";
    const char* payload = "Hello from example!";
    rc = spm_xp_named_metadata_create(meta, name, payload, strlen(payload));
    if (rc != SPM_XP_SUCCESS) {
        printf("spm_xp_named_metadata_create failed: %d\n", rc);
    }

    /* lookup and print */
    void* addr = NULL;
    size_t outsz = 0;
    rc = spm_xp_named_metadata_get_address(meta, name, &addr, &outsz);
    if (rc == SPM_XP_SUCCESS && addr != NULL) {
        printf("Found '%s' size=%zu: %.*s\n", name, outsz, (int)outsz, (char*)addr);
    } else {
        printf("spm_xp_named_metadata_get_address failed: %d\n", rc);
    }

    /* delete entry */
    rc = spm_xp_named_metadata_delete(meta, name);
    printf("delete returned: %d\n", rc);

    /* cleanup */
    spm_xp_named_metadata_close(meta);
    spm_xp_shm_unlink(shm_name);

    printf("example completed\n");
    return 0;
}