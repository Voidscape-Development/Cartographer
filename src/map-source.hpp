#pragma once

#include <QImage>
#include <QJsonObject>
#include <functional>
#include <obs-module.h>

// Editor access to a Map source's latest render. The listener is called from the render thread.
QImage mapSourcePreview(obs_source_t *source, QString *status);
void setMapSourceListener(obs_source_t *source, std::function<void()> listener);
QJsonObject mapSourceSettings(obs_data_t *settings); // Settings merged over defaults
void registerMapSource();
