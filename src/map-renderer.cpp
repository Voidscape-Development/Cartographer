#include "map-renderer.hpp"
#include "map-style.hpp"

#include <mln/gfx/backend_scope.hpp>
#include <mln/gfx/headless_backend.hpp>
#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/map.hpp>
#include <mln/map/map_observer.hpp>
#include <mln/map/map_options.hpp>
#include <mln/storage/network_status.hpp>
#include <mln/storage/resource_options.hpp>
#include <mln/style/style.hpp>
#include <mln/util/logging.hpp>
#include <mln/util/run_loop.hpp>
#include <mln/util/timer.hpp>

#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include <obs-module.h>
#include <plugin-support.h>

namespace {

struct Job {
	const void *owner;
	QJsonObject settings;
	std::function<void(RenderResult)> done;
};

std::mutex mutex;
std::condition_variable wake;
std::deque<Job> jobs;
std::thread worker;
std::string cachePath;
bool quit = false;

struct LogToObs : mln::Log::Observer {
	bool onRecord(mln::EventSeverity severity, mln::Event, int64_t, const std::string &msg) override
	{
		if (severity >= mln::EventSeverity::Warning)
			obs_log(severity == mln::EventSeverity::Error ? LOG_ERROR : LOG_WARNING, "MapLibre: %s",
				msg.c_str());
		return true;
	}
};

QFont font(const QJsonObject &s, double pixels, double spacing = 0, int weight = QFont::Normal)
{
	QFont f(s["font"].toString());
	f.setPixelSize(qMax(1, int(pixels)));
	f.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
	f.setWeight(QFont::Weight(weight));
	return f;
}

void drawMarkers(QImage &map, const QJsonObject &s, mln::HeadlessFrontend &frontend)
{
	const double unit = qMin(s["width"].toInt(), s["height"].toInt()) / 100.0;
	QPainter p(&map);
	p.setRenderHint(QPainter::Antialiasing);
	p.setFont(font(s, unit * 2.2, 0, QFont::DemiBold));
	for (const QJsonValue &value : s["markers"].toArray()) {
		const QJsonObject m = value.toObject();
		const auto px =
			frontend.pixelForLatLng({qBound(-85.0, m["lat"].toDouble(), 85.0), m["lon"].toDouble()});
		const QPointF at(px.x, px.y);
		p.setPen(QPen(QColor(s["color_bg"].toString()), unit * 0.35));
		p.setBrush(QColor(s["color_marker"].toString()));
		p.drawEllipse(at, unit, unit);
		QPainterPath label;
		label.addText(at + QPointF(unit * 1.8, unit * 0.8), p.font(), m["label"].toString());
		p.strokePath(label, QPen(QColor(s["color_bg"].toString()), unit * 0.5, Qt::SolidLine, Qt::RoundCap,
					 Qt::RoundJoin));
		p.fillPath(label, QColor(s["color_text"].toString()));
	}
}

QImage drawOverlay(const QJsonObject &s)
{
	const int w = s["width"].toInt(), h = s["height"].toInt();
	QImage overlay(w, h, QImage::Format_RGBA8888_Premultiplied);
	overlay.fill(Qt::transparent);
	const bool top = s["text_pos"].toString() == "top";
	const double unit = qMin(w, h) / 100.0;
	QPainter p(&overlay);
	p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
	if (s["show_text"].toBool() && s["fade"].toBool() && !s["transparent"].toBool()) {
		QColor solid(s["color_bg"].toString()), clear = solid;
		clear.setAlpha(0);
		QLinearGradient fade(0, top ? 0 : h, 0, top ? h * 0.4 : h * 0.6);
		fade.setColorAt(0, solid);
		fade.setColorAt(0.35, QColor(solid.red(), solid.green(), solid.blue(), 215));
		fade.setColorAt(1, clear);
		p.fillRect(overlay.rect(), fade);
	}

	const double lat = s["lat"].toDouble(), lon = s["lon"].toDouble();
	const QString coords = QString("%1° %2 / %3° %4")
				       .arg(qAbs(lat), 0, 'f', 4)
				       .arg(lat < 0 ? 'S' : 'N')
				       .arg(qAbs(lon), 0, 'f', 4)
				       .arg(lon < 0 ? 'W' : 'E');
	struct Line {
		QString text;
		QFont font;
		double gap;
	};
	QList<Line> lines;
	if (s["show_text"].toBool())
		lines = {{s["title"].toString().toUpper(), font(s, unit * 7, unit * 1.2, QFont::Bold), unit * 2.5},
			 {s["subtitle"].toString().toUpper(), font(s, unit * 2.6, unit * 0.5), unit * 1.5}};
	if (s["show_text"].toBool() && s["show_coords"].toBool())
		lines << Line{coords, font(s, unit * 1.8, unit * 0.2), 0};

	p.setPen(QPen(QColor(s["color_text"].toString()), qMax(1.0, unit * 0.15)));
	double total = 0;
	for (const Line &line : lines)
		total += line.text.isEmpty() ? 0 : QFontMetricsF(line.font).height() + line.gap;
	double y = top ? unit * 5 : h - unit * 5 - total;
	for (int i = 0; i < lines.size(); i++) {
		const Line &line = lines[i];
		if (line.text.isEmpty())
			continue;
		const QFontMetricsF metrics(line.font);
		p.setFont(line.font);
		// Trailing letter spacing would push centered text off-center
		p.drawText(QRectF(line.font.letterSpacing(), y, w, metrics.height()),
			   Qt::AlignHCenter | Qt::AlignVCenter, line.text);
		y += metrics.height() + line.gap;
		if (i == 0) // Divider under the title
			p.drawLine(QPointF(w / 2.0 - unit * 6, y - line.gap / 2),
				   QPointF(w / 2.0 + unit * 6, y - line.gap / 2));
	}
	if (s["show_attribution"].toBool()) {
		p.setFont(font(s, unit * 1.3));
		p.setOpacity(0.6);
		p.drawText(QRectF(0, 0, w - unit, h - unit * 0.6), Qt::AlignRight | Qt::AlignBottom,
			   "© OpenStreetMap · OpenFreeMap");
	}
	return overlay;
}

QImage renderMap(mln::util::RunLoop &loop, const QJsonObject &s, mln::Seconds limit)
{
	{ // Fail here if no GPU context can be created: inside a Map the same error is fatal, thrown from destructors
		const auto probe = mln::gfx::HeadlessBackend::Create();
		mln::gfx::BackendScope scope(*probe->getRendererBackend());
	}
	// Same zoom on a larger canvas: the framed view stays in the middle with extra area around it for the animation
	const double extra = overscan(s);
	mln::HeadlessFrontend frontend({uint32_t(s["width"].toInt() * extra), uint32_t(s["height"].toInt() * extra)},
				       1);
	mln::Map map(frontend, mln::MapObserver::nullObserver(),
		     mln::MapOptions().withMapMode(mln::MapMode::Static).withSize(frontend.getSize()),
		     mln::ResourceOptions().withCachePath(cachePath).withMaximumCacheSize(1024ull << 20));
	map.getStyle().loadJSON(buildStyle(s).toStdString());
	map.jumpTo(mln::CameraOptions()
			   .withCenter(mln::LatLng{s["lat"].toDouble(), s["lon"].toDouble()})
			   .withZoom(s["zoom"].toDouble())
			   .withBearing(s["bearing"].toDouble())
			   .withPitch(s["pitch"].toDouble()));

	bool finished = false;
	std::exception_ptr error;
	mln::PremultipliedImage image;
	map.renderStill([&](std::exception_ptr e) {
		try { // The frame is only readable here; nothing may throw through MapLibre's run loop
			if (!(error = e))
				image = frontend.readStillImage();
		} catch (...) {
			error = std::current_exception();
		}
		finished = true;
		loop.stop();
	});
	mln::util::Timer timeout; // Tiles that cannot be fetched would otherwise retry forever
	timeout.start(limit, mln::Duration::zero(), [&] { loop.stop(); });
	loop.run();
	if (!finished)
		throw std::runtime_error("Timed out loading map data (offline and not cached yet?)");
	if (error)
		std::rethrow_exception(error);

	QImage result = QImage(image.data.get(), int(image.size.width), int(image.size.height), int(image.stride()),
			       QImage::Format_RGBA8888_Premultiplied)
				.copy();
	drawMarkers(result, s, frontend);
	return result;
}

RenderResult render(mln::util::RunLoop &loop, const QJsonObject &s)
{
	// Text-only changes reuse the last map, so typing a title does not redraw it
	static QJsonObject cachedKey;
	static QImage cachedMap;
	QJsonObject key = s;
	for (const char *textOnly :
	     {"title", "subtitle", "show_text", "show_coords", "text_pos", "fade", "show_attribution"})
		key.remove(textOnly);

	RenderResult result;
	try {
		if (key != cachedKey) {
			try {
				cachedMap = renderMap(loop, s, mln::Seconds(45));
			} catch (const std::exception &e) {
				// MapLibre revalidates cached data on every load, so without a connection even cached areas
				// fail. In offline mode it serves the cache as is, which works if the whole view is cached.
				const std::runtime_error online(e.what());
				mln::NetworkStatus::Set(mln::NetworkStatus::Status::Offline);
				try {
					cachedMap = renderMap(loop, s, mln::Seconds(5));
				} catch (...) {
					mln::NetworkStatus::Set(mln::NetworkStatus::Status::Online);
					throw online;
				}
				mln::NetworkStatus::Set(mln::NetworkStatus::Status::Online);
			}
			cachedKey = key;
		}
		result.map = cachedMap;
		result.overlay = drawOverlay(s);
	} catch (const std::exception &e) {
		result.error = e.what();
		obs_log(LOG_WARNING, "map render failed: %s", e.what());
	}
	return result;
}

void run()
{
	mln::Log::setObserver(std::make_unique<LogToObs>());
	mln::util::RunLoop loop;
	for (;;) {
		std::unique_lock lock(mutex);
		wake.wait(lock, [] { return quit || !jobs.empty(); });
		if (quit)
			return;
		const Job job = std::move(jobs.front());
		jobs.pop_front();
		lock.unlock();
		job.done(render(loop, job.settings));
	}
}

} // namespace

QImage RenderResult::preview() const
{
	if (map.isNull())
		return {};
	QRect framed(QPoint(), overlay.size());
	framed.moveCenter(map.rect().center());
	QImage image = map.copy(framed);
	QPainter(&image).drawImage(0, 0, overlay);
	return image;
}

void startRenderer(const std::string &tileCachePath)
{
	cachePath = tileCachePath;
	quit = false;
	worker = std::thread(run);
}

void stopRenderer()
{
	{
		std::lock_guard lock(mutex);
		quit = true;
		jobs.clear();
	}
	wake.notify_one();
	if (worker.joinable())
		worker.join();
}

void requestRender(const void *owner, const QJsonObject &settings, std::function<void(RenderResult)> done)
{
	{
		std::lock_guard lock(mutex);
		std::erase_if(jobs, [&](const Job &job) { return job.owner == owner; });
		jobs.push_back({owner, settings, std::move(done)});
	}
	wake.notify_one();
}
