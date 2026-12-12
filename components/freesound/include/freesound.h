#pragma once

void freesoundInit(QueueHandle_t);
void freesoundGetTags(const char *path);
void freesoundSearch(const char *query);
void freesoundGetInstance(const char *id);
void freesoundSetToken(const char *token);