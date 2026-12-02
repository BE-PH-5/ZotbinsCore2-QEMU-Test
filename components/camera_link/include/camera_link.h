#pragma once

// camera_link: the main controller's side of talking to the camera module over zb_link
//
// one stage per item: send PHOTO_REQ, wait for the camera to ack it, retry a couple times if the radio
// ate it. the classification comes back later as a RESULT and gets logged from the link's task, so a
// slow server never holds up counting the next item

#include "bin_types.h"
#include "esp_err.h"

// stage hooks for k_stages[] in main.c
esp_err_t camera_stage_init(void);
esp_err_t camera_stage_run(bin_reading_t *r);
