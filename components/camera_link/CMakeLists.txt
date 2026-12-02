idf_component_register(SRCS "camera_link.c"
                       INCLUDE_DIRS "include"
                       REQUIRES bin_types
                       PRIV_REQUIRES zb_link freertos log)
