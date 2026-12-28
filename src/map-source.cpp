#include "map-source.hpp"
#include "map-editor.hpp"
#include "map-renderer.hpp"
#include "map-style.hpp"

#include <QApplication>
#include <QJsonDocument>
#include <cmath>
#include <memory>
#include <mutex>

struct MapSource {
	std::mutex mutex; // Guards everything the render thread writes
	RenderResult pending;
	bool dirty = false;
	QImage preview;
	QString status;
	std::function<void()> listener;

	obs_source_t *source = nullptr;
	QJsonObject renderKey; // Settings of the last requested render
	gs_texture_t *map = nullptr, *overlay = nullptr;
	uint32_t width = 0, height = 0;
	QString anim;
	double speed = 1, zoomRange = 1, time = 0;
};
// Render callbacks may outlive the source, so they share ownership of its state
using MapSourceRef = std::shared_ptr<MapSource>;

static MapSource *get(void *data)
{
	return static_cast<MapSourceRef *>(data)->get();
}

static MapSource *get(obs_source_t *source)
{
	return get(obs_obj_get_data(source));
}

QJsonObject mapSourceSettings(obs_data_t *settings)
{
	QJsonObject merged = defaults();
	const QJsonObject set = QJsonDocument::fromJson(obs_data_get_json(settings)).object();
	for (auto it = set.begin(); it != set.end(); ++it)
		merged[it.key()] = it.value();
	// Hand-edited or imported settings must not reach MapLibre out of range
	merged["width"] = qBound(16, merged["width"].toInt(), 8192);
	merged["height"] = qBound(16, merged["height"].toInt(), 8192);
	merged["lat"] = qBound(-85.0, merged["lat"].toDouble(), 85.0);
	return merged;
}

QImage mapSourcePreview(obs_source_t *source, QString *status)
{
	MapSource *s = get(source);
	std::lock_guard lock(s->mutex);
	*status = s->status;
	return s->preview;
}

void setMapSourceListener(obs_source_t *source, std::function<void()> listener)
{
	MapSource *s = get(source);
	std::lock_guard lock(s->mutex);
	s->listener = std::move(listener);
}

static void update(void *data, obs_data_t *settings)
{
	const MapSourceRef &ref = *static_cast<MapSourceRef *>(data);
	MapSource *s = ref.get();
	QJsonObject json = mapSourceSettings(settings);
	s->width = uint32_t(json["width"].toInt());
	s->height = uint32_t(json["height"].toInt());
	s->anim = json["anim"].toString();
	s->speed = json["anim_speed"].toDouble();
	s->zoomRange = overscan(json);

	json.remove("anim_speed"); // Does not affect the rendered textures
	if (json == s->renderKey)
		return;
	s->renderKey = json;
	{
		std::lock_guard lock(s->mutex);
		s->status = obs_module_text("Status.Rendering");
		if (s->listener)
			s->listener();
	}
	requestRender(s, json, [ref](RenderResult result) {
		std::lock_guard lock(ref->mutex);
		ref->status = result.error;
		if (result.error.isEmpty()) {
			ref->preview = result.preview();
			ref->pending = std::move(result);
			ref->dirty = true;
		}
		if (ref->listener)
			ref->listener();
	});
}

static void *create(obs_data_t *settings, obs_source_t *source)
{
	auto *ref = new MapSourceRef(std::make_shared<MapSource>());
	(*ref)->source = source;
	update(ref, settings);
	return ref;
}

static void destroy(void *data)
{
	MapSource *s = get(data);
	obs_enter_graphics();
	gs_texture_destroy(s->map);
	gs_texture_destroy(s->overlay);
	obs_leave_graphics();
	delete static_cast<MapSourceRef *>(data);
}

static void upload(gs_texture_t *&texture, const QImage &image)
{
	const uint8_t *pixels = image.constBits();
	gs_texture_destroy(texture);
	texture = gs_texture_create(uint32_t(image.width()), uint32_t(image.height()), GS_RGBA, 1, &pixels, 0);
}

// Draws the given texture region stretched over the source; float UVs keep slow pans free of pixel stepping
static void draw(gs_texture_t *texture, float w, float h, float u, float v, float size)
{
	gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
	gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), texture);
	while (gs_effect_loop(effect, "Draw")) {
		gs_render_start(true);
		for (int i = 0; i < 4; i++) {
			const float x = float(i & 1), y = float(i >> 1);
			gs_vertex2f(x * w, y * h);
			gs_texcoord(u + x * size, v + y * size, 0);
		}
		gs_render_stop(GS_TRISTRIP);
	}
}

static void render(void *data, gs_effect_t *)
{
	MapSource *s = get(data);
	if (std::unique_lock lock(s->mutex); s->dirty) {
		const RenderResult result = std::move(s->pending);
		s->dirty = false;
		lock.unlock();
		upload(s->map, result.map);
		upload(s->overlay, result.overlay);
	}
	if (!s->map)
		return;

	// The map canvas is zoomRange times the output; the animation moves a window across it, 1:1 at its smallest
	float size = 1, u = 0, v = 0;
	if (s->anim != "none") {
		const double t = s->time * s->speed;
		const double zoom = s->anim == "panzoom" ? 1 + (s->zoomRange - 1) * (0.6 + 0.4 * sin(t * 0.11))
							 : s->zoomRange;
		size = float(1 / zoom);
		u = float((1 - size) * (0.5 + 0.5 * sin(t * 0.07)));
		v = float((1 - size) * (0.5 + 0.5 * sin(t * 0.05)));
	}

	const bool srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA); // Textures are premultiplied
	draw(s->map, float(s->width), float(s->height), u, v, size);
	draw(s->overlay, float(s->width), float(s->height), 0, 0, 1);
	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(srgb);
}

static obs_properties_t *properties(void *)
{
	obs_properties_t *props = obs_properties_create();
	obs_properties_add_button(props, "edit", obs_module_text("OpenEditor"),
				  [](obs_properties_t *, obs_property_t *, void *data) {
					  // The properties dialog keeps the source alive while this modal editor is open
					  MapEditor(get(data)->source, QApplication::activeWindow()).exec();
					  return false;
				  });
	return props;
}

void registerMapSource()
{
	static obs_source_info info = {};
	info.id = "cartographer_map";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB;
	info.icon_type = OBS_ICON_TYPE_IMAGE;
	info.get_name = [](void *) {
		return obs_module_text("MapSource");
	};
	info.create = create;
	info.destroy = destroy;
	info.update = update;
	info.video_render = render;
	info.video_tick = [](void *data, float seconds) {
		get(data)->time += seconds;
	};
	info.get_width = [](void *data) {
		return get(data)->width;
	};
	info.get_height = [](void *data) {
		return get(data)->height;
	};
	info.get_properties = properties;
	obs_register_source(&info);
}
