#pragma once

#include <QDialog>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QTimer>
#include <functional>
#include <obs-module.h>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class Preview;

// Custom editor for a Map source: edits a copy of its settings and applies changes live
class MapEditor : public QDialog {
public:
	MapEditor(obs_source_t *source, QWidget *parent);
	~MapEditor() override;
	void reject() override;

private:
	QWidget *locationTab();
	QWidget *styleTab();
	QWidget *textTab();
	QWidget *markersTab();
	QWidget *animationTab();

	// Widgets bound to a settings key
	QDoubleSpinBox *number(const char *key, double min, double max, double step, int decimals);
	QCheckBox *check(const char *key, const QString &label);
	QLineEdit *text(const char *key);
	QComboBox *choice(const char *key, const QList<QPair<QString, QString>> &options);
	QPushButton *color(const char *key);

	void set(const QString &key, const QJsonValue &value);
	void refresh(); // Push settings into all widgets and schedule a render
	void apply(const QJsonObject &values);
	void search(const QString &query);
	void addMarker(double lat, double lon);
	void geoAt(QPointF offset, double &lat, double &lon) const; // Output pixels from the map center

	obs_source_t *source;
	QJsonObject settings, original;
	QList<std::function<void()>> refreshers;
	bool loading = false;
	QTimer debounce;
	QNetworkAccessManager network;
	Preview *preview;
	QLabel *status;
	QComboBox *theme;
	QTableWidget *markers;
};
