# zb_link: the message format + radio link between the main controller and the camera module
# the same folder is copied into both repos, keep them identical (see README.md here)
idf_component_register(SRCS "zb_link_msg.c" "zb_link.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES esp_wifi freertos log)
