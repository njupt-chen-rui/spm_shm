#include <stdio.h>
#include <stdlib.h>

#include "spm_ip_shm.h"

int main() {
  spm_ip_shm_mgr_t* mgr = NULL;
  const char* name = "debug_test_shm";
  if (spm_ip_open_shm(&mgr, name) == SPM_IP_SUCCESS) {
    // Cleanup
    if (spm_ip_destroy_shm(&mgr, name) != SPM_IP_SUCCESS) {
      fprintf(stderr, "destroy_shm failed\n");
      return 10;
    }
  }

  size_t shm_size = 4 * 1024 * 1024;
  printf("Creating shared memory '%s' size=%zu\n", name, shm_size);
  if (spm_ip_create_shm(&mgr, name, shm_size) != SPM_IP_SUCCESS) {
    fprintf(stderr, "spm_ip_create_shm failed\n");
    return 1;
  }

  for (int i = 0; i < 10; ++i) {
    void* a1 = NULL;
    if (spm_ip_shm_allocate(mgr, 128, &a1) != SPM_IP_SUCCESS || a1 == NULL) {
      fprintf(stderr, "shm_allocate failed\n");
      spm_ip_destroy_shm(&mgr, name);
      return 2;
    }
    printf("allocated 128 bytes at %p\n", a1);

    if(i & 1){
      if (spm_ip_shm_deallocate(mgr, a1) != SPM_IP_SUCCESS) {
        fprintf(stderr, "shm_free failed\n");
        spm_ip_destroy_shm(&mgr, name);
        return 3;
      }
      printf("freed 128 bytes at %p\n", a1);
    }
  }

  // Cleanup
  if (spm_ip_destroy_shm(&mgr, name) != SPM_IP_SUCCESS) {
    fprintf(stderr, "destroy_shm failed\n");
    return 10;
  }

  printf("shared memory destroyed\n");
  return 0;
}