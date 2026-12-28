#include "map-editor.hpp"
#include "map-source.hpp"
#include "map-style.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QPainter>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QUrlQuery>
#include <cmath>
#include <plugin-support.h>

static const double PI = 3.14159265358979323846;

// Web Mercator in MapLibre's 512px world units
static QPointF project(double lat, double lon, double zoom)
{
	const double size = 512 * std::pow(2, zoom), s = std::sin(lat * PI / 180);
	return {(lon + 180) / 360 * size, (0.5 - std::log((1 + s) / (1 - s)) / (4 * PI)) * size};
}

// Shows the latest render; drag pans, the wheel zooms and the context menu places markers
class Preview : public QWidget {
public:
	std::function<void(QPointF)> panned, markerPlaced; // Offsets in output pixels
	std::function<void(double)> zoomed;

	void setImage(const QImage &newImage)
	{
		image = newImage;
		drag = {};
		update();
	}

private:
	double scale() const { return qMin(width() / double(image.width()), height() / double(image.height())); }

	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.fillRect(rect(), QColor(24, 24, 24));
		if (image.isNull())
			return;
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		const QSizeF size = QSizeF(image.size()) * scale();
		p.drawImage(QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2) + drag, size),
			    image);
	}
	void mousePressEvent(QMouseEvent *event) override { last = event->position(); }
	void mouseMoveEvent(QMouseEvent *event) override
	{
		if (!(event->buttons() & Qt::LeftButton))
			return;
		drag += event->position() - last; // Shift the stale image until the new render arrives
		last = event->position();
		update();
	}
	void mouseReleaseEvent(QMouseEvent *event) override
	{
		if (event->button() == Qt::LeftButton && !image.isNull() && !drag.isNull())
			panned(-drag / scale());
	}
	void wheelEvent(QWheelEvent *event) override { zoomed(event->angleDelta().y() / 120.0 * 0.25); }
	void contextMenuEvent(QContextMenuEvent *event) override
	{
		QMenu menu;
		menu.addAction("Add marker here");
		if (!image.isNull() && menu.exec(event->globalPos()))
			markerPlaced((QPointF(event->pos()) - QPointF(width(), height()) / 2) / scale());
	}

	QImage image;
	QPointF drag, last;
};

MapEditor::MapEditor(obs_source_t *source_, QWidget *parent) : QDialog(parent), source(source_)
{
	setWindowTitle(QString("Cartographer – %1").arg(obs_source_get_name(source)));
	resize(1280, 720);
	obs_data_t *data = obs_source_get_settings(source);
	settings = original = mapSourceSettings(data);
	obs_data_release(data);

	preview = new Preview;
	preview->setMinimumSize(480, 320);
	preview->panned = [this](QPointF offset) {
		double lat, lon;
		geoAt(offset, lat, lon);
		settings["lat"] = lat;
		settings["lon"] = lon;
		refresh();
	};
	preview->zoomed = [this](double steps) {
		settings["zoom"] = qBound(1.0, settings["zoom"].toDouble() + steps, 18.0);
		refresh();
	};
	preview->markerPlaced = [this](QPointF offset) {
		double lat, lon;
		geoAt(offset, lat, lon);
		addMarker(lat, lon);
	};
	status = new QLabel;
	auto *hint = new QLabel("Drag to pan · scroll to zoom · right-click to add a marker");
	hint->setEnabled(false);

	auto *tabs = new QTabWidget;
	tabs->addTab(locationTab(), "Location");
	tabs->addTab(styleTab(), "Style");
	tabs->addTab(textTab(), "Text");
	tabs->addTab(markersTab(), "Markers");
	tabs->addTab(animationTab(), "Animation");
	tabs->setFixedWidth(400);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	connect(buttons, &QDialogButtonBox::accepted, this, [this] {
		apply(settings);
		accept();
	});
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

	auto *left = new QVBoxLayout;
	left->addWidget(preview, 1);
	auto *info = new QHBoxLayout;
	info->addWidget(hint);
	info->addStretch();
	info->addWidget(status);
	left->addLayout(info);
	auto *right = new QVBoxLayout;
	right->addWidget(tabs);
	right->addWidget(buttons);
	auto *layout = new QHBoxLayout(this);
	layout->addLayout(left, 1);
	layout->addLayout(right);

	debounce.setSingleShot(true);
	debounce.setInterval(300);
	connect(&debounce, &QTimer::timeout, this, [this] { apply(settings); });

	auto showRender = [this] {
		QString message;
		const QImage image = mapSourcePreview(source, &message);
		if (message.isEmpty()) // Otherwise still rendering or failed: keep the last good image
			preview->setImage(image);
		status->setText(message);
	};
	// Called on the render thread; the queued call is dropped if the editor is gone by then
	setMapSourceListener(source,
			     [this, showRender] { QMetaObject::invokeMethod(this, showRender, Qt::QueuedConnection); });
	showRender();
	refresh();
	debounce.stop(); // Nothing changed yet
}

MapEditor::~MapEditor()
{
	setMapSourceListener(source, nullptr);
}

void MapEditor::reject()
{
	debounce.stop();
	apply(original);
	QDialog::reject();
}

void MapEditor::apply(const QJsonObject &values)
{
	obs_data_t *data = obs_data_create_from_json(QJsonDocument(values).toJson().constData());
	obs_source_update(source, data);
	obs_data_release(data);
}

void MapEditor::set(const QString &key, const QJsonValue &value)
{
	if (loading || settings[key] == value)
		return;
	settings[key] = value;
	if (key.startsWith("color_")) {
		settings["theme"] = "Custom";
		theme->setCurrentText("Custom");
	}
	debounce.start();
}

void MapEditor::refresh()
{
	loading = true;
	for (const auto &refresher : refreshers)
		refresher();
	loading = false;
	debounce.start();
}

void MapEditor::geoAt(QPointF offset, double &lat, double &lon) const
{
	const double zoom = settings["zoom"].toDouble(), size = 512 * std::pow(2, zoom);
	const double bearing = settings["bearing"].toDouble() * PI / 180, c = std::cos(bearing), s = std::sin(bearing);
	const QPointF world = project(settings["lat"].toDouble(), settings["lon"].toDouble(), zoom) +
			      QPointF(offset.x() * c - offset.y() * s, offset.x() * s + offset.y() * c);
	lon = std::remainder(world.x() / size * 360 - 180, 360);
	lat = qBound(-85.0, std::atan(std::sinh(PI * (1 - 2 * world.y() / size))) * 180 / PI, 85.0);
}

QDoubleSpinBox *MapEditor::number(const char *key, double min, double max, double step, int decimals)
{
	auto *box = new QDoubleSpinBox;
	box->setRange(min, max);
	box->setSingleStep(step);
	box->setDecimals(decimals);
	refreshers << [=, this] {
		box->setValue(settings[key].toDouble());
	};
	connect(box, &QDoubleSpinBox::valueChanged, this, [=, this](double value) { set(key, value); });
	return box;
}

QCheckBox *MapEditor::check(const char *key, const QString &label)
{
	auto *box = new QCheckBox(label);
	refreshers << [=, this] {
		box->setChecked(settings[key].toBool());
	};
	connect(box, &QCheckBox::toggled, this, [=, this](bool on) { set(key, on); });
	return box;
}

QLineEdit *MapEditor::text(const char *key)
{
	auto *edit = new QLineEdit;
	refreshers << [=, this] {
		if (edit->text() != settings[key].toString())
			edit->setText(settings[key].toString());
	};
	connect(edit, &QLineEdit::textChanged, this, [=, this](const QString &value) { set(key, value); });
	return edit;
}

QComboBox *MapEditor::choice(const char *key, const QList<QPair<QString, QString>> &options)
{
	auto *box = new QComboBox;
	for (const auto &[value, label] : options)
		box->addItem(label, value);
	refreshers << [=, this] {
		box->setCurrentIndex(box->findData(settings[key].toString()));
	};
	connect(box, &QComboBox::activated, this, [=, this] { set(key, box->currentData().toString()); });
	return box;
}

QPushButton *MapEditor::color(const char *key)
{
	auto *button = new QPushButton;
	refreshers << [=, this] {
		const QColor value(settings[key].toString());
		button->setText(value.name());
		button->setStyleSheet(QString("background-color: %1; color: %2;")
					      .arg(value.name(), value.lightness() > 128 ? "black" : "white"));
	};
	connect(button, &QPushButton::clicked, this, [=, this] {
		const QColor picked = QColorDialog::getColor(QColor(settings[key].toString()), this);
		if (picked.isValid()) {
			set(key, picked.name());
			refresh();
		}
	});
	return button;
}

QWidget *MapEditor::locationTab()
{
	auto *page = new QWidget;
	auto *form = new QFormLayout(page);

	auto *query = new QLineEdit;
	query->setPlaceholderText("Search a city, region or address…");
	auto *go = new QPushButton("Search");
	auto *row = new QHBoxLayout;
	row->addWidget(query);
	row->addWidget(go);
	form->addRow(row);
	auto *results = new QListWidget;
	results->setObjectName("results");
	results->hide();
	form->addRow(results);
	connect(go, &QPushButton::clicked, this, [=, this] { search(query->text()); });
	connect(query, &QLineEdit::returnPressed, go, &QPushButton::click);
	connect(results, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
		const QJsonObject place = item->data(Qt::UserRole).toJsonObject();
		settings["lat"] = place["lat"].toString().toDouble();
		settings["lon"] = place["lon"].toString().toDouble();
		settings["title"] = place["name"].toString();
		settings["subtitle"] = place["address"]["country"].toString();
		refresh();
	});

	form->addRow("Latitude", number("lat", -85, 85, 0.01, 5));
	form->addRow("Longitude", number("lon", -180, 180, 0.01, 5));
	form->addRow("Zoom", number("zoom", 1, 18, 0.25, 2));
	form->addRow("Rotation (°)", number("bearing", -180, 180, 5, 1));
	form->addRow("Tilt (°)", number("pitch", 0, 60, 5, 1));

	auto *presets = new QComboBox;
	presets->addItem("Size presets…");
	for (const QSize size :
	     {QSize(1920, 1080), QSize(2560, 1440), QSize(1080, 1920), QSize(1080, 1350), QSize(1080, 1080)})
		presets->addItem(QString("%1 × %2").arg(size.width()).arg(size.height()), size);
	connect(presets, &QComboBox::activated, this, [=, this](int index) {
		if (index > 0) {
			settings["width"] = presets->itemData(index).toSize().width();
			settings["height"] = presets->itemData(index).toSize().height();
			refresh();
		}
		presets->setCurrentIndex(0);
	});
	form->addRow("Output size", presets);
	form->addRow("Width", number("width", 64, 4096, 10, 0));
	form->addRow("Height", number("height", 64, 4096, 10, 0));
	return page;
}

void MapEditor::search(const QString &query)
{
	if (query.trimmed().isEmpty())
		return;
	QUrl url("https://nominatim.openstreetmap.org/search");
	url.setQuery(QUrlQuery{{"format", "jsonv2"}, {"limit", "8"}, {"addressdetails", "1"}, {"q", query}});
	QNetworkRequest request(url);
	request.setHeader(QNetworkRequest::UserAgentHeader, QString("Cartographer-OBS/%1").arg(PLUGIN_VERSION));
	request.setTransferTimeout(10000);
	status->setText("Searching…");
	QNetworkReply *reply = network.get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply] {
		reply->deleteLater();
		auto *results = findChild<QListWidget *>("results");
		results->clear();
		for (const QJsonValue &place : QJsonDocument::fromJson(reply->readAll()).array())
			(new QListWidgetItem(place["display_name"].toString(), results))
				->setData(Qt::UserRole, place.toObject());
		results->setVisible(results->count() > 0);
		status->setText(reply->error() ? reply->errorString() : results->count() ? "" : "No places found");
	});
}

QWidget *MapEditor::styleTab()
{
	auto *page = new QWidget;
	auto *form = new QFormLayout(page);

	theme = new QComboBox;
	for (const Theme &entry : themes())
		theme->addItem(entry.name);
	theme->addItem("Custom");
	refreshers << [this] {
		theme->setCurrentText(settings["theme"].toString());
	};
	connect(theme, &QComboBox::activated, this, [this](int index) {
		if (index < themes().size()) {
			applyTheme(settings, themes()[index]);
			refresh();
		}
	});
	auto *save = new QPushButton("Save…"), *load = new QPushButton("Load…");
	auto *row = new QHBoxLayout;
	row->addWidget(theme, 1);
	row->addWidget(save);
	row->addWidget(load);
	form->addRow("Theme", row);
	const QString filter = "Cartographer theme (*.json)";
	connect(save, &QPushButton::clicked, this, [=, this] {
		const QString path = QFileDialog::getSaveFileName(this, "Save theme", "theme.json", filter);
		QJsonObject values;
		for (const QString &key : themeKeys())
			values[key] = settings[key];
		if (QFile file(path); !path.isEmpty() && file.open(QIODevice::WriteOnly))
			file.write(QJsonDocument(values).toJson());
	});
	connect(load, &QPushButton::clicked, this, [=, this] {
		QFile file(QFileDialog::getOpenFileName(this, "Load theme", {}, filter));
		if (!file.open(QIODevice::ReadOnly))
			return;
		const QJsonObject values = QJsonDocument::fromJson(file.readAll()).object();
		for (const QString &key : themeKeys())
			if (values.contains(key))
				settings[key] = values[key];
		refresh();
	});

	for (const ColorSlot &slot : colorSlots())
		form->addRow(slot.label, color(slot.key));
	form->addRow("Road width", number("road_width", 0.2, 5, 0.1, 1));
	auto *layers = new QGridLayout;
	layers->addWidget(check("show_water", "Water"), 0, 0);
	layers->addWidget(check("show_parks", "Parks"), 0, 1);
	layers->addWidget(check("show_buildings", "Buildings"), 0, 2);
	layers->addWidget(check("show_rail", "Railways"), 1, 0);
	layers->addWidget(check("show_labels", "Map labels"), 1, 1);
	form->addRow("Layers", layers);
	form->addRow(check("transparent", "Transparent background"));
	return page;
}

QWidget *MapEditor::textTab()
{
	auto *page = new QWidget;
	auto *form = new QFormLayout(page);
	form->addRow(check("show_text", "Show poster text"));
	form->addRow("Title", text("title"));
	form->addRow("Subtitle", text("subtitle"));
	form->addRow(check("show_coords", "Show coordinates"));

	auto *font = new QFontComboBox;
	refreshers << [=, this] {
		if (!settings["font"].toString().isEmpty())
			font->setCurrentFont(QFont(settings["font"].toString()));
	};
	connect(font, &QFontComboBox::activated, this, [=, this] { set("font", font->currentFont().family()); });
	form->addRow("Font", font);
	form->addRow("Position", choice("text_pos", {{"bottom", "Bottom"}, {"top", "Top"}}));
	form->addRow(check("fade", "Fade the map behind the text"));
	auto *attribution = check("show_attribution", "Show map data credit");
	attribution->setToolTip("OpenStreetMap data requires attribution. If you hide it here, credit\n"
				"\"© OpenStreetMap contributors\" elsewhere on your stream or its description.");
	form->addRow(attribution);
	return page;
}

QWidget *MapEditor::markersTab()
{
	auto *page = new QWidget;
	auto *layout = new QVBoxLayout(page);
	markers = new QTableWidget(0, 3);
	markers->setHorizontalHeaderLabels({"Label", "Latitude", "Longitude"});
	markers->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
	markers->setSelectionBehavior(QAbstractItemView::SelectRows);
	layout->addWidget(markers);

	refreshers << [this] {
		const QJsonArray list = settings["markers"].toArray();
		markers->setRowCount(int(list.size()));
		for (int i = 0; i < list.size(); i++) {
			markers->setItem(i, 0, new QTableWidgetItem(list[i]["label"].toString()));
			markers->setItem(i, 1,
					 new QTableWidgetItem(QString::number(list[i]["lat"].toDouble(), 'f', 5)));
			markers->setItem(i, 2,
					 new QTableWidgetItem(QString::number(list[i]["lon"].toDouble(), 'f', 5)));
		}
	};
	auto store = [this] {
		QJsonArray list;
		for (int i = 0; i < markers->rowCount() && markers->item(i, 2); i++)
			list << QJsonObject{{"label", markers->item(i, 0)->text()},
					    {"lat", markers->item(i, 1)->text().toDouble()},
					    {"lon", markers->item(i, 2)->text().toDouble()}};
		set("markers", list);
	};
	connect(markers, &QTableWidget::itemChanged, this, store);

	auto *add = new QPushButton("Add at map center"), *remove = new QPushButton("Remove selected");
	auto *row = new QHBoxLayout;
	row->addWidget(add);
	row->addWidget(remove);
	layout->addLayout(row);
	connect(add, &QPushButton::clicked, this,
		[this] { addMarker(settings["lat"].toDouble(), settings["lon"].toDouble()); });
	connect(remove, &QPushButton::clicked, this, [=, this] {
		markers->removeRow(markers->currentRow());
		store();
	});
	return page;
}

void MapEditor::addMarker(double lat, double lon)
{
	QJsonArray list = settings["markers"].toArray();
	list << QJsonObject{{"label", QString("Marker %1").arg(list.size() + 1)}, {"lat", lat}, {"lon", lon}};
	settings["markers"] = list;
	refresh();
}

QWidget *MapEditor::animationTab()
{
	auto *page = new QWidget;
	auto *form = new QFormLayout(page);
	form->addRow("Motion",
		     choice("anim",
			    {{"none", "None (static)"}, {"pan", "Slow pan"}, {"panzoom", "Slow pan and zoom"}}));
	form->addRow("Speed", number("anim_speed", 0.1, 10, 0.1, 1));
	form->addRow("Travel (%)", number("anim_amount", 5, 100, 5, 0));
	auto *note = new QLabel("Motion plays in OBS; this preview shows the framed view. "
				"Travel is how much extra map is rendered around it for the motion to drift into.");
	note->setWordWrap(true);
	note->setEnabled(false);
	form->addRow(note);
	return page;
}
