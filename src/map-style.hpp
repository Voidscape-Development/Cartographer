#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

// Settings are passed around as a JSON object (the OBS source settings merged over defaults()).
struct ColorSlot {
	const char *key;
	const char *label;
};

struct Theme {
	const char *name;
	const char *colors[13]; // In colorSlots() order
};

const QList<ColorSlot> &colorSlots();
const QList<Theme> &themes();
QStringList themeKeys(); // Settings that make up a saved theme
void applyTheme(QJsonObject &settings, const Theme &theme);

const QJsonObject &defaults();
double overscan(const QJsonObject &settings); // Extra resolution rendered so the animation can pan/zoom
QByteArray buildStyle(const QJsonObject &settings);
