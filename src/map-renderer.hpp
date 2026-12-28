#pragma once

#include <QImage>
#include <QJsonObject>
#include <functional>
#include <string>

struct RenderResult {
	QImage map;     // Styled map with markers, overscan() times the output size
	QImage overlay; // Poster text and fade at output size
	QString error;
	QImage preview() const; // The framed view with the overlay, at output size
};

// Renders on a single MapLibre worker thread; a newer request from the same owner replaces a queued one.
void startRenderer(const std::string &tileCachePath);
void stopRenderer();
void requestRender(const void *owner, const QJsonObject &settings, std::function<void(RenderResult)> done);
