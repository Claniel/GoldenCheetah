// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef GC_baseline_ltm_h
#define GC_baseline_ltm_h

// The proof for M8, see 11.4 of CHARTING.md: every curve of every LTM chart in the repository as a formula, beside what
// LTM works out for it. Included by baseline.cpp.

#include "ChartKinds.h"
#include "ChartOptions.h"
#include "LTMConvert.h"
#include "LTMPlot.h"
#include "LTMWindow.h"
#include "Measures.h"
#include "RideFileCache.h"
#include "SearchFilterBox.h"
#include "Seasons.h"
#include "UserChartData.h"

READER(LTMCurveData, LTMData, &LTMPlot::createCurveData)

namespace {

struct LtmCurve { QString chart; MetricDetail detail; };

// what a curve is converted to, run for a period
struct Converted
{
    Converted(Context *context, UserChart *chart, const MetricDetail &m, const QString &period, const std::optional<FilterSet> &only = std::nullopt) : context(context), chart(chart)
    {
        can = LTMConvert::curve(context, m, series, why);
        shared.declared = FormulaParameters::in(ChartKind::find("trend", true).make().parameters);
        shared.values.insert("$group", period);
        if (!can) return;
        data.reset(new UserChartData(context, chart, series.string1, true, shared, series.values));
        // as UserChart::compute() does
        if (only) data->rt->only = only;
        if (!series.filter.isEmpty()) {
            if (!only) data->rt->only = DataFilter::filtersOf(context);
            data->rt->only->addFilter(true, SearchFilterBox::matches(context, series.filter));
        }
    }
    QStringList errors() const { return data->program->getErrors(); }

    // a time is in seconds, for an axis of times, and in LTM it was in hours
    QVector<double> run(RideItem *ride, const DateRange &range)
    {
        data->compute(ride, Specification(), range);
        QVector<double> y = data->y.asNumeric();
        const FormulaParameters own { FormulaParameters::in(series.string1), series.values };
        const FormulaParameter *of = ChartNames::subject(own);
        if (of && ChartNames::isTime(of->kind, of->allowed(series.values.value(of->name)).toString())) for (double &v : y) v /= 3600;
        return y;
    }

    Context *context;
    UserChart *chart;
    GenericSeriesInfo series;
    FormulaParameters shared;
    std::unique_ptr<UserChartData> data;
    bool can;
    QString why;
};

// every LTM chart in the repository, those we ship first
QList<QPair<QString, LTMSettings>> ltmCharts()
{
    QList<QPair<QString, LTMSettings>> charts;
    const QString repo = qEnvironmentVariable("GC_BASELINE_REPO");
    QStringList files;
    // those we ship first, so that the others are only what they add
    for (const QString &where : { QString("src/Resources/xml"), QString("test/charts") }) {
        QStringList some;
        QDirIterator i(repo + "/" + where, QDir::Files);
        while (i.hasNext()) some << i.next();
        std::sort(some.begin(), some.end(), [](const QString &a, const QString &b) { return qMakePair(!a.contains("perspectives"), a) < qMakePair(!b.contains("perspectives"), b); });
        files << some;
    }
    for (const QString &f : files) {
        auto i = QRegularExpression("[A-Za-z0-9+/\\\\]{300,}=*").globalMatch(textOf(f));
        while (i.hasNext()) {
            const QByteArray bytes = QByteArray::fromBase64(i.next().captured().remove('\\').toLatin1());
            int version;
            const int count = countCurves(bytes, version);
            if (count < 1 || count > 50 || version > LTM_VERSION_NUMBER) continue;
            charts << qMakePair(QFileInfo(f).fileName(), decode(bytes));
        }
    }
    return charts;
}

QList<LtmCurve> ltmCurves()
{
    QList<LtmCurve> curves;
    QSet<QString> seen;
    for (const auto &chart : ltmCharts()) {
        const LTMSettings &settings = chart.second;
        for (const MetricDetail &m : settings.metrics) {
            const bool pd = m.type == METRIC_ESTIMATE;
            const QString key = QStringList({ QString::number(m.type), m.symbol, m.uunits == "Ramp" ? "Ramp" : "", m.type == METRIC_FORMULA ? m.formula + QString::number(m.formulaType) : "", m.datafilter,
                m.type == METRIC_BEST ? QString("%1 %2 %3").arg(m.duration).arg(m.duration_units).arg(m.series) : "", pd ? m.model + QString(" %1 %2 %3").arg(m.estimate).arg(m.wpk).arg(m.estimateDuration) : "",
                m.type == METRIC_STRESS || m.type == METRIC_BANISTER ? QString::number(m.stressType) : "", m.type == METRIC_D_MEASURE ? QString("%1/%2").arg(m.measureGroup).arg(m.measureField) : "",
                m.curveStyle == QwtPlotCurve::Steps ? "bars" : "" }).join("|");
            if (seen.contains(key)) continue;
            seen << key;
            curves << LtmCurve { chart.first + " " + settings.name, m };
        }
    }
    return curves;
}

// what can be drawn on top of a curve, for values that it is known for
void testOnTop(Context *context, Results &results)
{
    using namespace ChartEngine;
    std::unique_ptr<UserChart> chart;
    const auto draw = [&](const QString &y, const QString &options, int type = GC_CHART_LINE) -> const ChartSpec& {
        chart.reset(new UserChart(NULL, context, true));
        chart->resize(600, 400);
        chart->show();
        chart->applySettings(QString("{\"title\":\"T\",\"type\":%1,\"SERIES\":[{\"name\":\"A\",\"xname\":\"x\",\"yname\":\"y\",\"legend\":true,\"line\":1,\"size\":1,\"opacity\":100,\"color\":\"#ff0000\",%2,"
                                     "\"program\":\"{ x { seq(46000,46019,1); } y { a <- seq(0,19,1); %3; } }\"}]}").arg(type).arg(options, y));
        chart->setDateRange(DateRange(QDate(2026, 1, 1), QDate(2026, 12, 31)));
        settle(20);
        return engines(chart.get()).value(0).scene()->spec();
    };
    const auto marker = [](const ChartSpec &spec, MarkerSpec::Kind kind) { for (const MarkerSpec &m : spec.markers) if (m.kind == kind) return m; return MarkerSpec(); };
    // the furthest that a trend line is from what it should be
    const auto off = [&](const QString &y, int which, std::function<double(double)> of, int type = GC_CHART_LINE) {
        const QVector<QLineF> lines = marker(draw(y, QString("\"trendline\":%1").arg(which), type), MarkerSpec::Segments).segments;
        double most = lines.isEmpty() ? 1e9 : 0;
        for (const QLineF &l : lines) for (const QPointF &p : { l.p1(), l.p2() }) most = std::max(most, std::abs(p.y() - of(type == GC_CHART_BAR ? p.x() : p.x() - 46000)));
        return most;
    };
    const double linear = off("2*a+3", GenericSeriesInfo::Linear, [](double x) { return 2 * x + 3; }), quadratic = off("a*a-4*a+7", GenericSeriesInfo::Quadratic, [](double x) { return x * x - 4 * x + 7; }),
                 mean = off("a+1", GenericSeriesInfo::Mean, [](double) { return 10.5; }), moving = off("a*0+6", GenericSeriesInfo::Moving, [](double) { return 6; }),
                 bars = off("2*a+3", GenericSeriesInfo::Linear, [](double x) { return 2 * x + 3; }, GC_CHART_BAR);
    results.check("trend lines are where they should be", linear < 1e-6 && quadratic < 1e-6 && mean < 1e-9 && moving < 1e-9 && bars < 1e-6, QString("off by %1 linear, %2 quadratic, %3 average, %4 moving, %5 over bars").arg(linear).arg(quadratic).arg(mean).arg(moving).arg(bars));
    // one that follows a rise is behind it, but goes up all the way
    const QVector<QLineF> rise = marker(draw("a+1", "\"trendline\":3"), MarkerSpec::Segments).segments;
    results.check("a moving average follows", rise.count() == 19 && std::all_of(rise.begin(), rise.end(), [](const QLineF &l) { return l.p2().y() > l.p1().y() && l.p2().y() <= l.p2().x() - 46000 + 1; }), QString::number(rise.count()));

    const QString spiky = "a[5] <- 90; a[12] <- 80; a[13] <- 85; a[16] <- -40; a";
    const QVector<int> some = marker(draw(spiky, "\"highest\":2,\"lowest\":1"), MarkerSpec::Points).samples, peaks = marker(draw(spiky, "\"highest\":3,\"lowest\":1,\"peaks\":true"), MarkerSpec::Points).samples,
                       outliers = marker(draw(spiky, "\"outliers\":2"), MarkerSpec::Points).samples, bar = marker(draw(spiky, "\"highest\":2", GC_CHART_BAR), MarkerSpec::Points).samples;
    const auto list = [](const QVector<int> &v) { QStringList s; for (int i : v) s << QString::number(i); return s.join(","); };
    results.check("the highest, the lowest and outliers are marked", some == QVector<int>({ 5, 13, 16 }) && peaks.mid(0, 2) == QVector<int>({ 5, 13 }) && !peaks.contains(12) && outliers.contains(5) && bar == QVector<int>({ 5, 13 }),
                  QStringList({ list(some), list(peaks), list(outliers), list(bar) }).join(" | "));

    const auto missing = [&](const QString &options) {
        const Column &c = *draw("a[7] <- 0; a[8] <- 0; a+bool(a=0)*0", options).series.value(0).data->column(1);
        int n = 0;
        for (int i=0; i<c.count(); i++) n += !std::isfinite(c[i]);
        return QString("%1 of %2").arg(n).arg(c.count());
    };
    const QString left = missing("\"skipzeros\":true"), gap = missing("\"skipzeros\":true,\"gaps\":true");
    results.check("zeros are left out, or leave a gap", left == "0 of 17" && gap == "3 of 20", left + ", " + gap);
    const auto hides = [&](const QString &options) { draw("a", options); return engines(chart.get()).value(0).scene()->hidden("A"); };
    results.check("a curve can be hidden at first", hides("\"hidden\":true") && !hides("\"hidden\":false"));
}

// How a chart is drawn that is not how LTM draws it: each curve, what is on top of it, and where its axis starts
QStringList drawnOtherwise(LTMWindow &was, UserChart &now, const LTMSettings &settings, int &compared)
{
    using namespace ChartEngine;
    QStringList wrong;
    LTMPlot *plot = was.findChild<LTMPlot*>();
    const Engine engine = engines(&now).value(0);
    if (!plot) return QStringList("no LTM plot");
    const ChartSpec &spec = engine.scene()->spec();
    QList<QwtPlotCurve*> curves;
    for (QwtPlotItem *item : plot->itemList(QwtPlotItem::Rtti_PlotCurve)) curves << static_cast<QwtPlotCurve*>(item);
    const auto named = [&](const QString &name) -> QwtPlotCurve* { for (QwtPlotCurve *c : curves) if (c->title().text() == name) return c; return nullptr; };

    QStringList names;
    for (const MetricDetail &m : settings.metrics) names << m.uname;
    for (const MetricDetail &m : settings.metrics) {
        if (names.count(m.uname) > 1) continue; // can't be told apart in LTM
        const QwtPlotCurve *c = named(m.uname);
        const SeriesSpec *s = spec.find(m.uname);
        const auto differs = [&](const QString &what) { wrong << QString("%1, %2: %3").arg(settings.name, m.uname, what); };
        if (!c || !s) { if (c && c->dataSize() > 1 && c->maxYValue() != 0) differs("is not there"); continue; }
        compared++;

        const bool line = m.curveStyle == QwtPlotCurve::Lines, bar = m.curveStyle == QwtPlotCurve::Steps || m.curveStyle == QwtPlotCurve::Sticks;
        const bool symbol = !bar && c->style() != QwtPlotCurve::NoCurve && c->symbol() && c->symbol()->style() != QwtSymbol::NoSymbol;
        if ((s->type == SeriesSpec::Bar) != bar) differs("bars");
        if (!bar && (s->line != Qt::NoPen) != line) differs("a line");
        if (!bar && (s->symbol != Symbol::None) != symbol) differs("symbols");
        if (engine.scene()->hidden(s->id) == c->isVisible()) differs("hidden");
        if (!bar && (s->type == SeriesSpec::Area) != m.fillCurve) differs("filled");

        const AxisSpec *axis = spec.axis(s->yaxis);
        const double unit = axis->kind == AxisSpec::Time ? 3600 : 1;
        const bool any = s->data->column(s->y)->highest() != 0 || s->data->column(s->y)->lowest() != 0;
        const double from = plot->axisScaleDiv(c->yAxis()).lowerBound(), start = engine.scene()->range(s->yaxis).from / unit;
        // one that qwt fits starts at a round number, and we start at the lowest there is
        const bool fits = plot->axisAutoScale(c->yAxis()), flat = s->data->column(s->y)->highest() == s->data->column(s->y)->lowest();
        const double step = plot->axisStepSize(c->yAxis()) > 0 ? plot->axisStepSize(c->yAxis()) : plot->axisInterval(c->yAxis()).width() / 2;
        if (axis->zero == fits) differs("whether zero is on its axis");
        if (any && !flat && (fits ? start < from - 1e-6 || start - from > step : (from == 0) != (start == 0) || (from < 0) != (start < 0))) differs(QString("axis from %1 not %2").arg(start).arg(from));

        const MarkerSpec *trend = nullptr, *points = nullptr;
        for (const MarkerSpec &k : spec.markers) {
            if (k.series != s->id) continue;
            if (k.kind == MarkerSpec::Segments) trend = &k;
            if (k.kind == MarkerSpec::Points && k.values) points = &k;
        }
        const QwtPlotCurve *had = named(m.uname + " trend");
        if (!had) had = named(m.uname + " average");
        if (any && bool(had) != bool(trend)) differs("trend line");
        const QwtPlotCurve *best = named(m.uname + " Best");
        if (!best) best = named("Best " + m.uname);
        if (best && any) for (size_t i=0; i<best->dataSize(); i++) {
            const double y = best->sample(i).y();
            if (y == 0) continue;
            bool found = false;
            if (points) for (int k : points->samples) found |= std::abs((*s->data->column(s->y))[k] / unit - y) <= std::abs(y) * 1e-6;
            if (!found) differs(QString("%1 is not marked").arg(y));
        }
    }
    return wrong;
}

// A window of LTM as it was saved is a User Chart when it is opened
void testRetiredLTM(Context *context, Results &results)
{
    using namespace ChartEngine;
    typedef QList<QStringList> Saved;
    const auto settingsOf = [](GcChartWindow *chart) { for (const ChartProperty &p : ChartProperty::read(chart)) if (p.name == "settings") return p.value; return QString(); };
    const auto object = [&](GcChartWindow *chart) { return QJsonDocument::fromJson(settingsOf(chart).toUtf8()).object(); };

    // those of the layouts we ship
    int opened = 0;
    QStringList wrong;
    for (const QString &file : { "home-perspectives.xml", "plan-perspectives.xml" }) {
        const QString text = textOf(qEnvironmentVariable("GC_BASELINE_REPO") + "/src/Resources/xml/" + file);
        auto i = QRegularExpression("<chart id=\"7\"(.*?)</chart>", QRegularExpression::DotMatchesEverythingOption).globalMatch(text);
        while (i.hasNext()) {
            const QString body = i.next().captured(1);
            Saved saved;
            QHash<QString, QString> had;
            auto k = QRegularExpression("<property name=\"(\\w+)\" type=\"(\\w+)\" value=\"([^\"]*)\"").globalMatch(body);
            while (k.hasNext()) {
                const auto m = k.next();
                saved << QStringList { m.captured(1), m.captured(2), m.captured(3) };
                had.insert(m.captured(1), m.captured(3));
            }
            const auto chart = openSaved(context, GcWindowTypes::LTM, saved);
            const QJsonObject a = object(chart.get());
            const LTMSettings curves = decode(QByteArray::fromBase64(had["settings"].toLatin1()));
            const QString group = a["values"].toObject()["$group"].toString("week").trimmed();
            opened++;
            QStringList bad;
            if (chart->type() != GcWindowTypes::UserTrends) bad << "type";
            if (a["SERIES"].toArray().count() != curves.metrics.count()) bad << "curves";
            if (group != LTMConvert::period(had["bin"].toInt() + 1)) bad << "group " + group;
            if (a["events"].toBool() != (had["events"] == "1") || a["preset"].toBool() != (had["preset"] == "1")) bad << "events or preset";
            if ((a["legendpos"].toInt() == ChartSpec::Nowhere) != (had["legend"] == "0")) bad << "legend";
            if (a["dates"].toObject()["mode"].toInt() != had["useSelected"].toInt()) bad << "dates";
            for (const ChartProperty &p : ChartProperty::read(chart.get())) if (p.name == "bin" || p.name == "preset" || p.type == "LTMSettings") bad << "saves " + p.name;
            const auto again = openSaved(context, chart->type(), { { "settings", "QString", settingsOf(chart.get()) } });
            if (settingsOf(again.get()) != settingsOf(chart.get())) bad << "changes when loaded again";
            if (!bad.isEmpty()) wrong << had["title"] + ": " + bad.join(", ");
        }
    }
    results.check("the LTM windows of a layout are opened as User Charts", opened > 10 && wrong.isEmpty(), QString("%1 of them. %2").arg(opened).arg(wrong.join("; ")));
    const auto pmc = openSaved(context, GcWindowTypes::PerformanceManager, {}), blank = openSaved(context, GcWindowTypes::LTM, {});
    results.check("so is a Performance Manager, and a new one", object(pmc.get())["SERIES"].toArray().count() == 3 && object(blank.get())["kind"].toString().trimmed() == "trend" && object(blank.get())["SERIES"].toArray().count() > 0,
                  QString("%1 curves, and %2 with %3").arg(object(pmc.get())["SERIES"].toArray().count()).arg(object(blank.get())["kind"].toString()).arg(object(blank.get())["SERIES"].toArray().count()));

    // a chart file ends any text with a space, so that is what no filter looks like in one
    QStringList filters;
    for (int id : { int(GcWindowTypes::LTM), 34 }) for (const char *none : { "search: ", "filter: ", "search:", "" }) {
        const auto chart = openSaved(context, id, { { "filter", "QString", none }, { "useSelected", "int", "0" } });
        if (!SearchFilterBox::isNull(object(chart.get())["filter"].toString()) || object(chart.get())["filter"].toString() != "") filters << QString("%1 '%2'").arg(id).arg(none);
    }
    results.check("a chart file with no filter has none", filters.isEmpty(), filters.join(", "));

    // one that follows the sidebar, and one that doesn't
    const QList<LTMSettings> presets = context->athlete->presets;
    context->athlete->presets.clear();
    for (const auto &one : ltmCharts()) if (one.first == "charts.xml" && context->athlete->presets.count() < 3) context->athlete->presets << one.second;
    const auto curvesOf = [&](GcChartWindow *chart) { QStringList names; for (const QJsonValue &v : object(chart)["SERIES"].toArray()) names << v.toObject()["name"].toString().trimmed(); return names; };
    QStringList followed;
    for (bool follows : { true, false }) {
        const QByteArray bytes = encode(context->athlete->presets[0]);
        const auto chart = openSaved(context, GcWindowTypes::LTM, { { "bin", "int", "2" }, { "events", "bool", "1" }, { "preset", "bool", follows ? "1" : "0" }, { "settings", "LTMSettings", QString(bytes.toBase64()) } });
        const auto saved = openSaved(context, chart->type(), { { "settings", "QString", settingsOf(chart.get()) } }); // and once it is saved as what it is now
        for (GcChartWindow *c : { chart.get(), saved.get() }) {
            const QStringList before = curvesOf(c);
            context->notifyPresetSelected(1);
            context->notifyPresetSelected(99);
            const QStringList after = curvesOf(c);
            QStringList want;
            for (const MetricDetail &m : context->athlete->presets[follows ? 1 : 0].metrics) want << m.uname;
            const QJsonObject a = object(c);
            if (after != want || (before == after) == follows || a["values"].toObject()["$group"].toString().trimmed() != "month" || !a["events"].toBool() || c->property("preset").toBool() != follows) followed << QString("%1: %2").arg(follows).arg(after.join(","));
            context->notifyPresetSelected(0);
        }
    }
    context->athlete->presets = presets;
    results.check("one that follows the sidebar shows what is selected there, grouped as it was", followed.isEmpty(), followed.join("; "));

    // seasons, events and today
    Seasons *seasons = context->athlete->seasons;
    const QList<Season> had = seasons->seasons;
    const QDate today = QDate::currentDate(), starts = today.addDays(-60), race = today.addDays(20);
    const DateRange year(today.addDays(-100), today.addDays(40), "This");
    Season build, other;
    build.setName("Build");
    build.setAbsoluteStart(starts);
    build.setAbsoluteEnd(today.addDays(60));
    build.events << SeasonEvent("Race", race) << SeasonEvent("Long ago", today.addDays(-300)) << SeasonEvent("Same day", race);
    other = build;
    other.events.clear();
    other.setName("This"); // what is shown is not a line on it
    seasons->seasons = { build, other };
    const QDate epoch(1900, 1, 1);
    int pictures = 0;
    const auto lines = [&](const QString &chart, QPair<double, double> *axis = nullptr) {
        UserChart shown(NULL, context, true);
        shown.resize(700, 400);
        shown.show();
        shown.applySettings(chart);
        shown.setDateRange(year);
        settle(30);
        shown.grab().save(out.filePath(QString("ltm-lines-%1.png").arg(++pictures)));
        const ChartScene *scene = engines(&shown).value(0).scene();
        QMap<QString, double> at;
        for (const MarkerSpec &m : scene->spec().markers) if (m.kind == MarkerSpec::Level) at.insert(m.label, m.at);
        if (axis) *axis = { scene->range(scene->spec().series.value(0).xaxis).from, scene->range(scene->spec().series.value(0).xaxis).to };
        return at;
    };
    const auto chartOf = [&](int style, bool events, int group) {
        LTMSettings settings;
        settings.groupBy = group;
        settings.events = events;
        MetricDetail m;
        m.symbol = "total_distance";
        m.uname = "Distance";
        m.uunits = "km";
        m.curveStyle = QwtPlotCurve::CurveStyle(style);
        settings.metrics << m;
        GenericChartInfo info;
        QList<GenericSeriesInfo> all;
        QList<GenericAxisInfo> axes;
        LTMConvert::chart(context, settings, info, all, axes);
        return UserChart::write(info, all, axes);
    };
    QPair<double, double> axis;
    const auto on = lines(chartOf(QwtPlotCurve::Lines, true, LTM_DAY), &axis), off = lines(chartOf(QwtPlotCurve::Lines, false, LTM_DAY)), bars = lines(chartOf(QwtPlotCurve::Steps, true, LTM_DAY));
    const auto is = [&](const QMap<QString, double> &at, double from) { return at.count() == 4 && at["Build"] == epoch.daysTo(starts) - from && at["Race"] == epoch.daysTo(race) - from && at["Same day"] == at["Race"] && at["Today"] == epoch.daysTo(today) - from; };
    results.check("there are lines for seasons, events and today", is(on, 0) && off.keys() == QStringList("Today"), QStringList(on.keys()).join(",") + " | " + QStringList(off.keys()).join(","));
    results.check("and on bars, where their period is", is(bars, epoch.daysTo(year.from)), QStringList(bars.keys()).join(",") + QString(" %1").arg(bars.value("Race")));
    results.check("all the dates are there, with or without anything on them", axis.first == epoch.daysTo(year.from) && axis.second == epoch.daysTo(year.to), QString("%1 to %2").arg(axis.first).arg(axis.second));
    seasons->seasons = had;
}

// whole charts, saved and loaded again as a layout does, and drawn
void testConverted(MainWindow *, Context *context, const DateRange &range, const QStringList &some, Results &results)
{
    const auto open = [&](UserChart &chart, const QString &settings) {
        chart.resize(900, 500);
        chart.show();
        chart.applySettings(settings);
        chart.setDateRange(range);
        settle(50);
    };
    int charts = 0, curves = 0, drawn = 0, compared = 0;
    QStringList without, lost, undated, otherwise;
    QSet<QString> done;
    for (auto one : ltmCharts()) {
        // it was saved with any number at all when it was not known, and the window says what it is
        if (one.second.groupBy < LTM_DAY || one.second.groupBy > LTM_ALL) one.second.groupBy = LTM_DAY;
        GenericChartInfo info, info2;
        QList<GenericSeriesInfo> all, all2;
        QList<GenericAxisInfo> axes;
        without << LTMConvert::chart(context, one.second, info, all, axes);
        const QString saved = UserChart::write(info, all, axes);
        UserChart::read(saved, info2, all2, axes);
        if (UserChart::write(info2, all2, axes) != saved || all.count() != all2.count()) lost << one.second.name;
        charts++;
        curves += all.count();
        if (done.contains(saved)) continue;
        done << saved;
        const bool shipped = one.first == "home-perspectives.xml";

        UserChart chart(NULL, context, true);
        open(chart, saved);
        for (const ChartEngine::AxisSpec &a : engines(&chart).value(0).scene()->spec().axes) if (!a.vertical && a.kind != ChartEngine::AxisSpec::Date && (a.kind != ChartEngine::AxisSpec::Category || a.categories.value(0).toInt() > 40000)) undated << one.second.name;
        if (shipped) for (const GenericSeriesInfo &series : (chart.*get(UserChartSeries()))) drawn += series.yseries.count() > 0;
        const QString name = QString("ltm-%1-").arg(charts, 2, 10, QChar('0'));
        if (shipped) chart.grab().save(out.filePath(name + "now.png"));

        LTMWindow was(context);
        was.resize(900, 500);
        was.show();
        was.applySettings(one.second);
        was.setProperty("bin", one.second.groupBy - 1);
        was.setProperty("legend", one.second.legend);
        was.setProperty("dateRange", QVariant::fromValue<DateRange>(range));
        was.refreshPlot();
        settle(50);
        otherwise << drawnOtherwise(was, chart, one.second, compared);
        if (!shipped) continue;
        was.grab().save(out.filePath(name + "was.png"));
        fprintf(stderr, "CONVERTED %s %s\n", name.toUtf8().constData(), one.second.name.toUtf8().constData());
    }
    results.check("every LTM chart is converted, saved and loaded again", charts > 50 && lost.isEmpty(), QString("%1 charts, %2 curves, lost: %3").arg(charts).arg(curves).arg(lost.join(", ")));
    results.check("and none of their curves is left out", without.isEmpty(), without.join("; "));
    results.check("they have dates along them", undated.isEmpty(), undated.join("; "));
    for (const QString &what : otherwise) fprintf(stderr, "OTHERWISE %s\n", what.toUtf8().constData());
    results.check("each curve is drawn as LTM draws it, and what is on top of it", compared > 100 && otherwise.isEmpty(), QString("%1 curves, %2 differ").arg(compared).arg(otherwise.count()));
    results.check("they have something to show", drawn > 20, QString::number(drawn));

    // the filter that a curve has of its own, with that of the sidebar and without
    LTMSettings settings;
    settings.groupBy = LTM_WEEK;
    const QStringList filters { "", "filter:Distance > 40", "search:Swim" };
    for (const QString &filter : filters) {
        MetricDetail m;
        m.type = METRIC_DB;
        m.symbol = "total_distance";
        m.uname = "Distance";
        m.uunits = "km";
        m.datafilter = filter;
        settings.metrics << m;
    }
    GenericChartInfo info;
    QList<GenericSeriesInfo> all;
    QList<GenericAxisInfo> axes;
    LTMConvert::chart(context, settings, info, all, axes);
    // which the dialog of a curve keeps, and can take away
    {
        GenericSeriesInfo series = all[2];
        const auto edit = [&](const QString &filter) {
            EditUserSeriesDialog dialog(context, true, series, FormulaParameters());
            SearchFilterBox *box = dialog.findChild<SearchFilterBox*>();
            if (!box) return QString("no box");
            if (!filter.isNull()) box->setFilter(filter);
            dialog.okClicked();
            return series.filter;
        };
        series.gaps = series.hidden = series.peaks = true;
        series.trendline = GenericSeriesInfo::Moving;
        series.highest = 4;
        series.lowest = 2;
        series.outliers = 7;
        const QString kept = edit(QString()), changed = edit("filter:Distance > 10"), none = edit("filter:");
        results.check("the filter of a curve is in its dialog", kept == filters[2] && changed == "filter:Distance > 10" && none == "", QStringList({ kept, changed, none }).join(" | "));
        const auto all = [](const GenericSeriesInfo &s) { return s.gaps && s.hidden && s.peaks && s.trendline == GenericSeriesInfo::Moving && s.highest == 4 && s.lowest == 2 && s.outliers == 7; };
        GenericChartInfo info2;
        QList<GenericSeriesInfo> all2;
        QList<GenericAxisInfo> axes2;
        UserChart::read(UserChart::write(info, { series }, axes), info2, all2, axes2);
        results.check("and so is what is on top of it, and it is saved", all(series) && all2.count() == 1 && all(all2[0]));
    }
    testOnTop(context, results);
    testRetiredLTM(context, results);
    const RideMetric *distance = RideMetricFactory::instance().rideMetric("total_distance");
    for (bool sidebar : { false, true }) {
        context->ishomefiltered = sidebar;
        context->homeFilters = sidebar ? some : QStringList();
        UserChart chart(NULL, context, true);
        open(chart, UserChart::write(info, all, axes));
        QStringList wrong;
        for (int i=0; i<filters.count(); i++) {
            const QStringList pass = SearchFilterBox::matches(context, filters[i]);
            double want = 0, got = 0;
            for (RideItem *item : context->athlete->rideCache->rides())
                if (range.pass(item->dateTime.date()) && pass.contains(item->fileName) && (!sidebar || some.contains(item->fileName))) want += item->getForSymbol(distance->symbol(), true);
            for (double v : (chart.*get(UserChartSeries())).value(i).yseries) got += v;
            if (!want || std::abs(want - got) > 0.01) wrong << QString("%1: %2 not %3").arg(filters[i]).arg(got).arg(want);
        }
        results.check(QString("a curve has a filter of its own, or a search%1").arg(sidebar ? ", with that of the sidebar" : ""), wrong.isEmpty(), wrong.join("; "));
    }
    context->ishomefiltered = false;
    context->homeFilters.clear();
}

void testLTM(MainWindow *window, Context *context, RideItem *ride, Results &results)
{
    // ChartTest has rides only. Some become runs and swims, and there are measures, or there is nothing to compare
    QList<RideItem*> rides;
    for (RideItem *item : context->athlete->rideCache->rides()) if (item != ride) rides << item;
    for (MeasuresGroup *group : context->athlete->measures->getGroups()) {
        QList<Measure> all;
        for (int i=0; i<60; i++) {
            Measure m;
            m.when = QDateTime(QDate(2026,6,20).addDays(i*3), QTime(7,0,0));
            for (int k=0; k<group->getFieldSymbols().count() && k<MAX_MEASURES; k++) m.values[k] = 40 + k + (i*7) % 11;
            all << m;
        }
        group->setMeasures(all);
    }
    for (bool swim : { false, true }) if (auto zones = const_cast<PaceZones*>(context->athlete->paceZones(swim))) zones->setZonesFromCV(zones->addZoneRange(QDate(2000,1,1), swim ? 4 : 15, swim ? 3.5 : 14));
    for (int i=0; i<rides.count(); i++) {
        if (i % 4 == 1 || i % 7 == 3) rides[i]->ride()->setTag("Sport", i % 4 == 1 ? "Run" : "Swim");
        rides[i]->ride()->setTag("RPE", QString::number(3 + i % 5));
        rides[i]->isstale = true;
        rides[i]->refresh();
    }
    // tests, that get better. Those of runs are what the Banister chart is about
    for (int i=0; i<rides.count(); i+=5) if (RideItem *item = rides[i]) if (item->ride()->dataPoints().count() > 900)
        item->newInterval("Test", 100 + i, 700 + i*3, 0, 1, Qt::red, true);
    context->notifyRefreshUpdate(QDate()); // what is worked out from them, again

    LTMPlot *plot = ltmPlot(window, context);
    if (!plot) { results.check("there is an LTM chart to compare with", false); return; }
    const DateRange whole(QDate(2026,6,22), QDate(2026,12,21), "Baseline"), midweek(QDate(2026,7,1), QDate(2026,11,18), "Midweek");
    DateRange range = whole;
    LTMSettings settings, *was = plot->*get(LTMPlotSettings());
    plot->*get(LTMPlotSettings()) = &settings;
    UserChart chart(NULL, context, true);

    static const QHash<int, QString> types { { 1, "metric" }, { 2, "PMC" }, { 5, "best" }, { 6, "estimate" }, { 7, "stress" }, { 8, "formula" }, { 9, "measure" }, { 10, "performance" }, { 11, "banister" } };
    const struct { int ltm; const char *name; } periods[] = { { LTM_DAY, "day" }, { LTM_WEEK, "week" }, { LTM_MONTH, "month" } };
    QMap<QString, QPair<double, double>> took;
    // where no chart in the repository tells one function from another: a filter that leaves out some of what counts
    QList<LtmCurve> curves = ltmCurves();
    QSet<int> filtered;
    for (const LtmCurve &curve : QList<LtmCurve>(curves)) {
        if (filtered.contains(curve.detail.type) || (curve.detail.type == METRIC_BANISTER) || curve.detail.symbol.contains("rpe") || curve.detail.datafilter.startsWith("filter:")) continue;
        filtered << curve.detail.type;
        LtmCurve another = curve;
        another.chart = "FILTERED " + curve.chart;
        another.detail.datafilter = "filter:Distance > 40"; // some of them, see below
        curves << another;
        if (curve.detail.type != METRIC_PERFORMANCE) continue;
        another = curve;
        another.detail.submax = true;
        another.detail.tests = false;
        curves << another;
    }
    struct Tally { int same = 0, empty = 0, neither = 0; QStringList wrong; };
    QMap<QString, Tally> tallies;
    QStringList some;
    for (int i=0; i<rides.count(); i++) if (i % 3) some << rides[i]->fileName;
    enum Variant { Plain, Sidebar, Midweek };
    int split = 0; // curves that a filter of their own changes
    for (Variant variant : { Plain, Sidebar, Midweek }) {
    const bool sidebar = variant == Sidebar;
    range = variant == Midweek ? midweek : whole;
    settings.start = QDateTime(range.from.addDays(1 - range.from.dayOfWeek()), QTime(0,0)); // as LTMWindow has it for weeks
    settings.end = QDateTime(range.to, QTime(23,59,59));
    settings.specification.setDateRange(range);
    // and one for all of them, as from the sidebar
    context->ishomefiltered = sidebar;
    context->homeFilters = sidebar ? some : QStringList();
    settings.specification.setFilterSet(sidebar ? FilterSet(true, some) : FilterSet());
    for (const LtmCurve &curve : curves) {
        MetricDetail m = curve.detail;
        const QString type = types.value(m.type) + (curve.chart.startsWith("FILTERED") ? "+filter" : "") + QStringList({ "", "+sidebar", "+midweek" }).value(variant);
        for (const auto &period : periods) {
            if (variant != Plain && period.ltm != LTM_WEEK) continue;
            settings.groupBy = period.ltm;
            settings.metrics = { m };
            settings.bests = NULL;
            QList<RideBest> bests;
            QVector<double> x, y;
            int n = -1;
            (plot->*get(LTMCurveData()))(context, &settings, m, x, y, n, false);
            QElapsedTimer timer;
            timer.start();
            if (m.type == METRIC_BEST) bests = RideFileCache::getAllBestsFor(context, settings.metrics, settings.specification);
            settings.bests = &bests;
            if (m.type == METRIC_BEST) m.bestSymbol = settings.metrics[0].bestSymbol;
            x.clear();
            y.clear();
            (plot->*get(LTMCurveData()))(context, &settings, m, x, y, n, false);
            const double old = timer.nsecsElapsed() / 1e6;
            if (type.endsWith("+filter")) { // or nothing is said by it
                LTMSettings all = settings;
                MetricDetail every = m;
                every.datafilter = "";
                all.metrics = { every };
                QList<RideBest> allBests;
                if (m.type == METRIC_BEST) allBests = RideFileCache::getAllBestsFor(context, all.metrics, all.specification);
                all.bests = &allBests;
                if (m.type == METRIC_BEST) every.bestSymbol = all.metrics[0].bestSymbol;
                QVector<double> ax, ay;
                int an = -1;
                plot->*get(LTMPlotSettings()) = &all;
                (plot->*get(LTMCurveData()))(context, &all, every, ax, ay, an, false);
                plot->*get(LTMPlotSettings()) = &settings;
                if (ay != y) split++;
                else fprintf(stderr, "NOSPLIT %s %s\n", type.toUtf8().constData(), period.name);
            }

            Tally &tally = tallies[type];
            QString line = QString("%1\t%2\t%3\t%4\t").arg(type, period.name, m.uname.isEmpty() ? m.symbol : m.uname, curve.chart);
            const std::optional<FilterSet> only = sidebar ? std::optional<FilterSet>(FilterSet(true, some)) : std::nullopt;
            Converted data(context, &chart, m, period.name, only);
            QString why = data.why;
            QMap<int, double> want;
            for (int i=0; i<=n && i<x.count(); i++) if (y[i]) want[int(x[i])] = y[i];
            if (m.type == METRIC_D_MEASURE) {
                // on purpose not what LTM has: the average of the readings there are, and not of every day
                want.clear();
                QMap<int, QVector<double>> all;
                const QDate start = settings.start.date();
                for (const Measure &one : context->athlete->measures->getGroup(m.measureGroup)->measures()) {
                    const QDate day = one.when.date();
                    if (day < range.from || day > range.to) continue;
                    all[period.ltm == LTM_DAY ? range.from.daysTo(day) : period.ltm == LTM_WEEK ? start.daysTo(day)/7 : (day.year()-start.year())*12 + day.month()-start.month()] << one.values[m.measureField];
                }
                for (auto i = all.constBegin(); i != all.constEnd(); ++i) want[i.key()] = std::accumulate(i->begin(), i->end(), 0.0) / i->count();
            }
            if (data.can) {
                if (data.errors().count()) {
                    // some in test/charts are of a language long gone
                    if (m.type == METRIC_FORMULA && want.isEmpty() && DataFilter(NULL, context, m.formula).getErrors().count()) tally.neither++;
                    else tally.wrong << line.simplified() + " can't be read";
                    why = "ERROR\t" + QString("LTM %1 points, %2: ").arg(want.count()).arg(m.type == METRIC_FORMULA && DataFilter(NULL, context, m.formula).getErrors().count() ? "nor can LTM" : "but LTM can") + data.errors().join("; ").simplified() + " IN " + data.series.string1.simplified();
                } else {
                    // the first may work out something that is kept
                    data.run(ride, range);
                    // but the program is a new one each time that a chart is drawn, so nothing that is in it counts
                    timer.restart();
                    Converted again(context, &chart, m, period.name, only);
                    again.run(ride, range);
                    const double now = timer.nsecsElapsed() / 1e6;
                    took[type].first += old;
                    took[type].second += now;
                    const QVector<double> got = data.run(ride, range);
                    int differ = 0, some = 0, inside = 0;
                    double worst = 0;
                    QString first;
                    for (int i=0; i<qMax(got.count(), want.isEmpty() ? 0 : want.lastKey()+1); i++) {
                        const double a = want.value(i), b = got.value(i), off = qAbs(a-b) / qMax(1e-9, qMax(qAbs(a), qAbs(b)));
                        if (b) some++;
                        if (off <= 1e-9 || (!a && !b)) continue;
                        if (!a && m.type == METRIC_FORMULA && m.formulaType == RideMetric::RunningTotal) continue; // it stays where it was
                        if (!differ++) first = QString("[%1] LTM %2 formula %3").arg(i).arg(a).arg(b);
                        worst = qMax(worst, off);
                        // LTM counts the days before the first ride as zero in the average of a period that is only partly
                        // before, a formula has no value for them
                        const bool edge = m.type == METRIC_BANISTER && i == want.firstKey();
                        // and the first week has all of its days for what there is for every day, whichever the range starts on
                        const bool before = variant == Midweek && i == 0 && (m.type == METRIC_PM || m.type == METRIC_STRESS || m.type == METRIC_ESTIMATE || m.type == METRIC_BANISTER);
                        if (!edge && !before) inside++;
                    }
                    if (inside) tally.wrong << line.simplified() + " " + first;
                    else if (want.isEmpty()) tally.empty++;
                    else tally.same++;
                    why = QString("%1\tLTM %2 points, formula %3, %4 differ, worst %5 %6").arg(want.isEmpty() && !some ? "EMPTY" : !differ ? "SAME" : worst < 0.02 ? "NEAR" : "DIFFERENT").arg(want.count()).arg(some).arg(differ).arg(worst).arg(first);
                }
            } else {
                tally.wrong << line.simplified() + " " + why;
                why = "NONE\t" + why + QString(", LTM %1 points").arg(want.count());
            }
            fprintf(stderr, "LTM\t%s\n", (line + why).toUtf8().constData());
        }
    }
    }
    range = whole;
    // a measure is in the units of the user, as in LTM. By day, where there is a reading, both have the same
    {
        GlobalContext::context()->useMetricUnits = false;
        MetricDetail m;
        m.type = METRIC_D_MEASURE;
        m.measureGroup = context->athlete->measures->getGroupSymbols().indexOf("Body");
        m.measureField = 0;
        settings.groupBy = LTM_DAY;
        settings.start = QDateTime(range.from, QTime(0,0));
        settings.end = QDateTime(range.to, QTime(23,59,59));
        settings.metrics = { m };
        QVector<double> x, y;
        int n = -1;
        (plot->*get(LTMCurveData()))(context, &settings, m, x, y, n, false);
        const QVector<double> got = Converted(context, &chart, m, "day").run(ride, range);
        GlobalContext::context()->useMetricUnits = true;
        int same = 0, other = 0;
        for (int i=0; i<=n && i<x.count(); i++) if (const double v = got.value(int(x[i]))) (std::abs(v - y[i]) < 1e-6 && v > 80 ? same : other)++;
        results.check("a measure is in the units of the user, as in LTM", same > 50 && !other, QString("%1 same, %2 not").arg(same).arg(other));
    }
    // a formula of the user may use any name, those of the program around it too
    {
        QString errors;
        const auto weekly = [&](const QString &formula) {
            MetricDetail m;
            m.type = METRIC_FORMULA;
            m.formula = formula;
            m.formulaType = RideMetric::Total;
            Converted data(context, &chart, m, "week");
            errors = data.errors().join("; ");
            return data.run(ride, range);
        };
        const QVector<double> plain = weekly("Distance * 2"), clash = weekly("{ n <- 2; v <- Distance; xx <- 5; ltm_n <- 7; v * n; }");
        results.check("a formula can use the names of the program around it", plain.count() > 20 && plain == clash, QString("%1 and %2, %3").arg(plain.count()).arg(clash.count()).arg(errors));
    }
    testConverted(window, context, range, some, results);
    // but one that was saved before has the numbers it had
    const auto pmcOf = [&](bool says) {
        UserChartData data(context, &chart, "{ y { pmc(TriScore, lts); } }", true);
        if (says) data.rt->only = FilterSet(true, some);
        data.compute(ride, Specification(), range);
        return data.y.asNumeric();
    };
    const QVector<double> saved = pmcOf(false), says = pmcOf(true);
    // and through a chart, that is what is on it
    const auto drawn = [&](const QString &extra) {
        UserChart shown(NULL, context, true);
        shown.resize(400, 300);
        shown.show();
        shown.applySettings("{\"title\":\"T\",\"type\":1," + extra + "\"SERIES\":[{\"name\":\"A\",\"xname\":\"x\",\"yname\":\"y\",\"program\":\"{ x { pmc(TriScore, date); } y { pmc(TriScore, lts); } }\"}]}");
        shown.setDateRange(range);
        return (shown.*get(UserChartSeries())).value(0).yseries;
    };
    context->ishomefiltered = true;
    context->homeFilters = some;
    const QVector<double> before = drawn(""), after = drawn("\"pagefilter\":true,");
    results.check("a chart that says it follows the sidebar does, and one that doesn't is as it was", before.count() && before == saved && after == says && before != after, QString("%1 and %2 days, last %3 and %4, wanted %5 and %6").arg(before.count()).arg(after.count()).arg(before.value(before.count()-1)).arg(after.value(after.count()-1)).arg(saved.value(saved.count()-1)).arg(says.value(says.count()-1)));
    context->ishomefiltered = false;
    results.check("pmc() follows the sidebar only where the chart says so", saved.count() && saved == pmcOf(false) && says.count() == saved.count() && says != saved);
    context->homeFilters.clear();
    // what is worked out for the activities of a range is kept, but never for others than it is of
    const auto range2 = [&](const QString &y) {
        UserChartData data(context, &chart, "{ y { " + y + "; } }", true);
        data.compute(ride, Specification(), range);
        return data.y.asNumeric();
    };
    for (const QString &y : { QString("meanmax(POWER)"), QString("dist(POWER, data)"), QString("bests(POWER, 60)") }) {
        const QVector<double> all = range2(y), few = range2("activities(\"Distance > 40\", " + y + ")");
        results.check(y + " is of the activities that activities() leaves", all.count() && few.count() && all != few && all == range2(y), QString("%1 and %2").arg(all.count()).arg(few.count()));
    }
    const int kept = context->athlete->cpxCache.count();
    const QVector<double> once = range2("activities(\"Distance > 40\", meanmax(POWER))");
    results.check("the bests of a filter are not worked out again", once.count() && kept > 0 && context->athlete->cpxCache.count() == kept, QString::number(kept));
    for (auto i = tallies.constBegin(); i != tallies.constEnd(); ++i)
        results.check(QString("a formula gives what LTM does for every %1").arg(i.key()), i->same > 4*i->empty && i->wrong.isEmpty(),
                      QString("%1 same, %2 with nothing to compare, %3 neither can read, wrong: %4").arg(i->same).arg(i->empty).arg(i->neither).arg(i->wrong.join("; ")));
    results.check("a filter of its own changes what LTM has", split >= 12, QString::number(split));
    // so that none of them goes without being noticed
    int same = 0;
    for (const Tally &tally : tallies) same += tally.same;
    results.check("there are as many curves as there were", same >= 1050, QString::number(same));
    int plain = 0;
    for (const QString &type : tallies.keys()) if (!type.contains("+")) plain++;
    results.check("there are curves of every type", plain == types.count(), QStringList(tallies.keys()).join(" "));
    for (auto i = took.constBegin(); i != took.constEnd(); ++i) fprintf(stderr, "TIME LTM %s: %.1f ms, formulas %.1f ms\n", i.key().toUtf8().constData(), i.value().first, i.value().second);
    // a long history: what it takes for each may not grow with how many there are
    double each[2];
    for (int i=0; i<2; i++) {
        const int n = i ? 40000 : 4000;
        UserChartData data(context, &chart, QString("{ finalise { a <- 0; all <- sapply(seq(0, %1, 1), { a[x] <- x; x; }); } y { a; } }").arg(n-1), true);
        QElapsedTimer timer;
        timer.start();
        data.compute(ride, Specification(), range);
        each[i] = timer.nsecsElapsed() / 1e3 / n;
        const QVector<double> got = data.y.asNumeric();
        fprintf(stderr, "TIME assign %d values: %.2f us each %s\n", n, each[i], data.program->getErrors().join(" ").toUtf8().constData());
        results.check(QString("%1 values are put in one by one").arg(n), got.count() == n && got.value(n-1) == n-1, QString::number(got.count()));
    }
    results.check("a longer vector takes no longer for each value", each[1] < 3*each[0], QString("%1 and %2 us").arg(each[0]).arg(each[1]));
    settings.bests = NULL;
    plot->*get(LTMPlotSettings()) = was;
}


// How long whole charts take with the activities that there are, which may be the thousands of a long history: LTM, and
// User Charts that show the same. Everything a chart does to have its values is in it, each time as if it were drawn again
void timeHistory(MainWindow *window, Context *context, RideItem *ride, Results &results)
{
    LTMPlot *plot = ltmPlot(window, context);
    if (!plot) { results.check("there is an LTM chart to compare with", false); return; }
    const QList<RideItem*> &rides = context->athlete->rideCache->rides();
    const DateRange range(rides.first()->dateTime.date(), rides.last()->dateTime.date(), "History");
    LTMSettings settings, *was = plot->*get(LTMPlotSettings());
    settings.start = QDateTime(range.from.addDays(1 - range.from.dayOfWeek()), QTime(0,0));
    settings.end = QDateTime(range.to, QTime(23,59,59));
    settings.specification.setDateRange(range);
    settings.groupBy = LTM_WEEK;
    plot->*get(LTMPlotSettings()) = &settings;
    UserChart chart(NULL, context, true);

    QMap<QString, QList<MetricDetail>> charts;
    for (int secs : { 5, 60, 300, 600 }) {
        MetricDetail m;
        m.type = METRIC_BEST;
        m.series = RideFile::watts;
        m.duration = secs;
        m.duration_units = 1;
        m.name = m.uname = m.symbol = m.bestSymbol = QString("best_%1").arg(secs);
        charts["bests"] << m;
    }
    for (int type : { STRESS_STS, STRESS_LTS, STRESS_SB }) {
        MetricDetail m;
        m.type = METRIC_STRESS;
        m.stressType = type;
        m.symbol = "coggan_tss";
        m.metric = RideMetricFactory::instance().rideMetric(m.symbol);
        charts["PMC"] << m;
    }
    for (const char *symbol : { "total_distance", "workout_time", "average_power", "coggan_np", "max_heartrate" }) {
        MetricDetail m;
        m.type = METRIC_DB;
        m.symbol = symbol;
        m.metric = RideMetricFactory::instance().rideMetric(symbol);
        charts["metrics"] << m;
    }
    for (const char *of : { "Average_Power * 2", "Distance / 3" }) {
        MetricDetail m;
        m.type = METRIC_FORMULA;
        m.formula = of;
        m.formulaType = RideMetric::Average;
        charts["formulas"] << m;
    }
    // a weight and an HRV every day of it
    for (MeasuresGroup *group : context->athlete->measures->getGroups()) {
        QList<Measure> all;
        for (QDate day = range.from; day <= range.to; day = day.addDays(1)) {
            Measure one;
            one.when = QDateTime(day, QTime(7,0,0));
            one.values[0] = 60 + day.dayOfYear() % 20;
            all << one;
        }
        group->setMeasures(all);
        MetricDetail m;
        m.type = METRIC_D_MEASURE;
        m.measureGroup = context->athlete->measures->getGroupSymbols().indexOf(group->getSymbol());
        m.measureField = 0;
        charts["measures"] << m;
    }
    for (int of : { ESTIMATE_CP, ESTIMATE_WPRIME }) {
        MetricDetail m;
        m.type = METRIC_ESTIMATE;
        m.model = "cp3";
        m.estimate = of;
        charts["estimates"] << m;
    }
    MetricDetail p;
    p.type = METRIC_PERFORMANCE;
    p.tests = p.perfs = true;
    charts["performances"] << p;
    MetricDetail b;
    b.type = METRIC_BANISTER;
    b.symbol = "coggan_tss";
    b.perfSymbol = "power_index";
    b.stressType = 2;
    charts["Banister"] << b;
    QStringList some;
    for (int i=0; i<rides.count(); i++) if (i % 3) some << rides[i]->fileName;
    for (const bool sidebar : { false, true }) {
        settings.specification.setFilterSet(sidebar ? FilterSet(true, some) : FilterSet());
        for (auto c = charts.constBegin(); c != charts.constEnd(); ++c) {
            QVector<double> old, now;
            double first = 0;
            for (int again=0; again<7; again++) {
                QElapsedTimer timer;
                timer.start();
                QList<RideBest> bests;
                settings.metrics = c.value();
                if (c.key() == "bests") bests = RideFileCache::getAllBestsFor(context, settings.metrics, settings.specification);
                settings.bests = &bests;
                for (const MetricDetail &m : settings.metrics) {
                    QVector<double> x, y;
                    int n = -1;
                    (plot->*get(LTMCurveData()))(context, &settings, m, x, y, n, false);
                    if (std::none_of(y.constBegin(), y.constEnd(), [](double v) { return v != 0; })) results.check("LTM has values for " + c.key(), false);
                }
                old << timer.nsecsElapsed() / 1e6;

                timer.restart();
                for (const MetricDetail &m : settings.metrics) {
                    Converted data(context, &chart, m, "week", sidebar ? std::optional<FilterSet>(FilterSet(true, some)) : std::nullopt);
                    if (!data.can || data.errors().count() || !data.run(ride, range).count()) results.check(c.key() + " " + m.symbol + " has values", false, data.why + (data.can ? data.errors().join(" ") : ""));
                }
                now << timer.nsecsElapsed() / 1e6;
                if (!again) first = now[0];
            }
            const double wasfirst = old[0];
            std::sort(old.begin(), old.end());
            std::sort(now.begin(), now.end());
            const QString what = c.key() + (sidebar ? " of a filter" : "");
            fprintf(stderr, "HISTORY %d activities, %s: LTM %.1f ms (first %.1f), User Chart %.1f ms (first %.1f)\n", int(rides.count()), what.toUtf8().constData(), old[3], wasfirst, now[3], first);
            // but a formula is more to run than what LTM has around one, about 2 us for each activity. It is still less than a frame
            const double most = c.key() == "formulas" ? qMin(5*old[3] + 1, 16.0) : 1.5*old[3] + 1;
            results.check(QString("a chart of %1 takes %2 LTM does").arg(what, c.key() == "formulas" ? "at most a few times what" : "no longer than"), now[3] < most, QString("%1 and %2 ms").arg(now[3]).arg(old[3]));
        }
    }
    // the filter of a page is asked of every activity each time that a chart on it is drawn, as a PMC needs those before the range
    {
        DataFilter filter(NULL, context, "Distance > 40 && isRide");
        QVector<double> times;
        int pass = 0;
        for (int again=0; again<7; again++) {
            QElapsedTimer timer;
            timer.start();
            pass = 0;
            for (RideItem *item : rides) pass += filter.evaluate(item, NULL).number() != 0;
            times << timer.nsecsElapsed() / 1e6;
        }
        std::sort(times.begin(), times.end());
        fprintf(stderr, "HISTORY %d activities, a page filter: %.1f ms, %d pass\n", int(rides.count()), times[3], pass);
        results.check("the filter of a page takes less than a frame", pass > 0 && pass < rides.count() && times[3] < 16.7, QString("%1 ms for %2 activities, %3 pass").arg(times[3]).arg(rides.count()).arg(pass));
    }
    // a page works its tiles out when it is told its dates, and not as each is added
    {
        OverviewWindow *shipped = NULL;
        for (OverviewWindow *w : window->findChildren<OverviewWindow*>()) if (w->type() == GcWindowTypes::OverviewTrends && w->findChild<ChartSpace*>()->allItems().count() > 3) shipped = w;
        if (!shipped) results.check("there is an Overview of dates", false);
        else {
            const QString saved = shipped->getConfiguration();
            OverviewWindow page(context, OverviewScope::TRENDS);
            page.resize(1200, 900);
            page.show();
            ChartSpace *space = page.findChild<ChartSpace*>();
            QElapsedTimer timer;
            timer.start();
            page.setConfiguration(saved);
            const double made = timer.nsecsElapsed() / 1e6;
            QStringList early;
            for (ChartSpaceItem *item : space->allItems()) if (!saysAlone(item).join("").isEmpty()) early << item->name;
            timer.restart();
            space->dateRangeChanged(range);
            const double told = timer.nsecsElapsed() / 1e6;
            QStringList after;
            for (ChartSpaceItem *item : space->allItems()) if (!saysAlone(item).join("").isEmpty()) after << item->name;
            fprintf(stderr, "HISTORY %d activities, a page of %d tiles: %.1f ms to make, %.1f ms for its dates\n", int(rides.count()), int(space->allItems().count()), made, told);
            results.check("tiles are worked out when the page has its dates, and not before", early.isEmpty() && after.count() > 3, QString("%1 ms and %2 ms. Before: %3. After: %4").arg(made).arg(told).arg(early.join(", "), after.join(", ")));
        }
    }
    settings.bests = NULL;
    plot->*get(LTMPlotSettings()) = was;
}

}
#endif
