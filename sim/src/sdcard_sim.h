#pragma once

/* opens (or creates and formats, new_size_mb large) the SD card image and mounts it */
int sim_sd_open(const char *image_path, unsigned new_size_mb);
int sim_sd_is_mounted(void);
/* copies a host directory's contents into the card's root / out of it */
int sim_sd_import(const char *host_dir);
int sim_sd_export(const char *host_dir);
