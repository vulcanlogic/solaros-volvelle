/* SPDX-License-Identifier: EUPL-1.2 */
/*
 * status_vm.h — host-facing API for the status-chrome VM instance.
 *
 * The status instance is the same portable core compiled with
 * VOLVELLE_INSTANCE_PREFIX=st_ (src/core/instance.h). Because the
 * prefix must stay defined wherever the mapped symbols expand, the
 * wrappers live in their own translation unit (status_vm.c) that keeps
 * it defined throughout; the host sees only these svm_* entry points
 * and never includes the core header twice.
 */
#ifndef VOLVELLE_STATUS_VM_H
#define VOLVELLE_STATUS_VM_H

#include <stdint.h>

int svm_boot(const char *rom_path);
int svm_reboot(unsigned int soft);
void svm_resize(int width, int height);
void svm_update(void);
void svm_eval_reset(void);
void svm_set_frame_cb(void (*redraw)(void), void (*resize)(int width, int height));
int svm_width(void);
int svm_height(void);
int svm_reqdraw(void);
int svm_vector(void);
void svm_wake(void);
const uint32_t *svm_pixels(void);
uint8_t svm_halted(void);
void svm_dump_state(void);
void svm_controller_down(uint8_t mask);
void svm_controller_up(uint8_t mask);
void svm_controller_key(uint8_t key);
void svm_mouse_down(uint8_t mask);
void svm_mouse_up(uint8_t mask);
void svm_mouse_pos(uint16_t x, uint16_t y);

#endif
