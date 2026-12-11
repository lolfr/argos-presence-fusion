# Lecture MLX90640 reprise telle quelle du projet m2_node_check (banc thermique ESP32-S3, non inclus) (testée sur le banc M2).
idf_component_register(SRCS "i2c_bus.c" "soft_i2c.c" "mlx90640_hal.c" "thermal_check.c" "melexis/MLX90640_API.c"
                       INCLUDE_DIRS "." "melexis"
                       REQUIRES driver esp_timer)
set_source_files_properties(melexis/MLX90640_API.c PROPERTIES COMPILE_FLAGS "-w")
