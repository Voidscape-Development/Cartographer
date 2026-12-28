#include "map-style.hpp"

#include <QJsonArray>
#include <QJsonDocument>

const QList<ColorSlot> &colorSlots()
{
	static const QList<ColorSlot> list = {
		{"color_bg", "Background"},       {"color_water", "Water"},        {"color_park", "Parks and green"},
		{"color_building", "Buildings"},  {"color_motorway", "Motorways"}, {"color_major", "Main roads"},
		{"color_mid", "Secondary roads"}, {"color_minor", "Minor roads"},  {"color_path", "Paths"},
		{"color_rail", "Railways"},       {"color_label", "Map labels"},   {"color_text", "Poster text"},
		{"color_marker", "Markers"},
	};
	return list;
}

const QList<Theme> &themes()
{
	static const QList<Theme> list = {
		{"Midnight",
		 {"#0b1020", "#16223f", "#12261f", "#141b33", "#f5c56b", "#e3e8f5", "#9aa5c4", "#4d5878", "#343d5c",
		  "#6b5d8a", "#8f9bbd", "#f3f1e7", "#ff6b5e"}},
		{"Parchment",
		 {"#f3ead7", "#a9c4c9", "#cdd6ae", "#e4d7bd", "#7a3b2e", "#5c4636", "#8a735c", "#b6a58a", "#cdbfa5",
		  "#9c8468", "#6d5a47", "#3d2e22", "#b3402e"}},
		{"Blueprint",
		 {"#123a6b", "#0d2c54", "#174579", "#1a4a85", "#ffffff", "#dbe9ff", "#a9c8f5", "#6f9bd6", "#4f7dbd",
		  "#8fb4ea", "#c4dbff", "#ffffff", "#ffd23f"}},
		{"Noir",
		 {"#0a0a0a", "#1c1c1c", "#121212", "#151515", "#ffffff", "#d9d9d9", "#9c9c9c", "#555555", "#333333",
		  "#444444", "#8a8a8a", "#ffffff", "#e63946"}},
		{"Paper",
		 {"#fafafa", "#d6d6d6", "#ececec", "#e6e6e6", "#111111", "#2b2b2b", "#5c5c5c", "#a3a3a3", "#c9c9c9",
		  "#b0b0b0", "#6b6b6b", "#111111", "#d62828"}},
		{"Forest",
		 {"#102018", "#0b2d33", "#1c3a26", "#16291f", "#e9d8a6", "#cfe1b9", "#94b49f", "#4f6f5a", "#36503f",
		  "#5d6b4f", "#9fb8a5", "#f1f0e1", "#ee9b00"}},
		{"Sunset",
		 {"#2b1331", "#3d1d4f", "#3a1a3a", "#34173b", "#ffb347", "#ff7e5f", "#e0567a", "#8c3b6e", "#5e2a55",
		  "#74406b", "#f2a7b8", "#ffe9d6", "#ffe066"}},
		{"Neon",
		 {"#05010d", "#0a0f2c", "#06130f", "#0d0620", "#ff2bd6", "#00f0ff", "#7a5cff", "#2c2f6b", "#1d1f4a",
		  "#39ff88", "#8fa0ff", "#f6f7ff", "#f9f871"}},
		{"Coastal",
		 {"#f1f5f4", "#7fb7c9", "#c5dcc2", "#e0e6e4", "#1f4e5f", "#2f6f82", "#5f97a6", "#a9c5cc", "#c9d9dc",
		  "#8aa9b0", "#3d6470", "#173b47", "#ef6f4a"}},
		{"Terracotta",
		 {"#e9d5c1", "#8fa9a3", "#c2b98f", "#dcc1a6", "#8c2f1b", "#a8472a", "#c06a45", "#d39a78", "#dcb89c",
		  "#a87a5e", "#7a4a36", "#5a2515", "#2f5d62"}},
	};
	return list;
}

QStringList themeKeys()
{
	QStringList keys = {"theme",     "show_water",  "show_parks", "show_buildings",
			    "show_rail", "show_labels", "road_width"};
	for (const ColorSlot &slot : colorSlots())
		keys << slot.key;
	return keys;
}

void applyTheme(QJsonObject &settings, const Theme &theme)
{
	settings["theme"] = theme.name;
	for (int i = 0; i < colorSlots().size(); i++)
		settings[colorSlots()[i].key] = theme.colors[i];
}

const QJsonObject &defaults()
{
	static const QJsonObject values = [] {
		QJsonObject d{
			{"lat", 48.8566},
			{"lon", 2.3522},
			{"zoom", 12.0},
			{"bearing", 0.0},
			{"pitch", 0.0},
			{"width", 1920},
			{"height", 1080},
			{"show_water", true},
			{"show_parks", true},
			{"show_buildings", true},
			{"show_rail", true},
			{"show_labels", false},
			{"road_width", 1.0},
			{"transparent", false},
			{"show_text", true},
			{"title", "Paris"},
			{"subtitle", "France"},
			{"show_coords", true},
			{"font", ""},
			{"text_pos", "bottom"},
			{"fade", true},
			{"show_attribution", true},
			{"markers", QJsonArray()},
			{"anim", "none"},
			{"anim_speed", 1.0},
			{"anim_amount", 20.0},
		};
		applyTheme(d, themes().first());
		return d;
	}();
	return values;
}

double overscan(const QJsonObject &s)
{
	return s["anim"].toString() == "none" ? 1.0 : 1.0 + qBound(5.0, s["anim_amount"].toDouble(), 100.0) / 100.0;
}

QByteArray buildStyle(const QJsonObject &s)
{
	const double scale = s["road_width"].toDouble(1.0);
	auto color = [&](const char *slot) {
		return s[QString("color_") + slot];
	};
	auto classes = [](const QStringList &names) {
		return QJsonArray{"in", QJsonArray{"get", "class"},
				  QJsonArray{"literal", QJsonArray::fromStringList(names)}};
	};
	// Line width in pixels at zoom 6, 12 and 18
	auto width = [&](double z6, double z12, double z18) {
		return QJsonArray{"interpolate",      QJsonArray{"exponential", 1.5},
				  QJsonArray{"zoom"}, 6,
				  z6 * scale,         12,
				  z12 * scale,        18,
				  z18 * scale};
	};
	QJsonArray layers;
	auto add = [&](const char *id, const char *type, const char *sourceLayer, const QJsonObject &paint,
		       const QJsonValue &filter = {}, const QJsonObject &layout = {}) {
		QJsonObject layer{{"id", id},
				  {"type", type},
				  {"source", "osm"},
				  {"source-layer", sourceLayer},
				  {"paint", paint}};
		if (!filter.isUndefined() && !filter.isNull())
			layer["filter"] = filter;
		if (!layout.isEmpty())
			layer["layout"] = layout;
		layers << layer;
	};
	const QJsonObject round{{"line-cap", "round"}, {"line-join", "round"}};
	auto road = [&](const char *id, const char *slot, const QStringList &names, const QJsonArray &w) {
		add(id, "line", "transportation", {{"line-color", color(slot)}, {"line-width", w}}, classes(names),
		    round);
	};

	if (!s["transparent"].toBool())
		layers << QJsonObject{{"id", "bg"},
				      {"type", "background"},
				      {"paint", QJsonObject{{"background-color", color("bg")}}}};
	if (s["show_parks"].toBool()) {
		add("landcover", "fill", "landcover", {{"fill-color", color("park")}, {"fill-opacity", 0.6}},
		    classes({"wood", "grass"}));
		add("park", "fill", "park", {{"fill-color", color("park")}});
	}
	if (s["show_water"].toBool()) {
		add("water", "fill", "water", {{"fill-color", color("water")}});
		add("waterway", "line", "waterway",
		    {{"line-color", color("water")}, {"line-width", width(0.3, 1.5, 8)}}, {}, round);
	}
	add("aeroway", "line", "aeroway", {{"line-color", color("mid")}, {"line-width", width(0.2, 2, 24)}},
	    classes({"runway", "taxiway"}));
	if (s["show_buildings"].toBool())
		add("building", "fill", "building", {{"fill-color", color("building")}});
	if (s["show_rail"].toBool())
		add("rail", "line", "transportation",
		    {{"line-color", color("rail")}, {"line-width", width(0.2, 0.8, 3)}}, classes({"rail", "transit"}));
	road("path", "path", {"path", "track"}, width(0.1, 0.4, 3));
	road("minor", "minor", {"minor", "service"}, width(0.1, 0.7, 10));
	road("mid", "mid", {"secondary", "tertiary"}, width(0.3, 1.4, 16));
	road("major", "major", {"primary", "trunk"}, width(0.5, 2.0, 20));
	road("motorway", "motorway", {"motorway"}, width(0.8, 2.6, 24));
	if (s["show_labels"].toBool()) {
		const QJsonObject paint{{"text-color", color("label")},
					{"text-halo-color", color("bg")},
					{"text-halo-width", 1.5}};
		const QJsonArray font{"Noto Sans Regular"},
			name{"coalesce", QJsonArray{"get", "name_en"}, QJsonArray{"get", "name"}};
		add("road-label", "symbol", "transportation_name", paint, {},
		    {{"symbol-placement", "line"}, {"text-field", name}, {"text-font", font}, {"text-size", 11}});
		add("place-label", "symbol", "place", paint, {},
		    {{"text-field", name}, {"text-font", font}, {"text-size", 14}, {"text-max-width", 8}});
	}

	const QJsonObject style{
		{"version", 8},
		{"glyphs", "https://tiles.openfreemap.org/fonts/{fontstack}/{range}.pbf"},
		{"sources", QJsonObject{{"osm", QJsonObject{{"type", "vector"},
							    {"url", "https://tiles.openfreemap.org/planet"}}}}},
		{"layers", layers},
	};
	return QJsonDocument(style).toJson(QJsonDocument::Compact);
}
