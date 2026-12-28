// SPDX-License-Identifier: GPL-2.0-or-later

#include "LTMConvert.h"

#include "Athlete.h"
#include "ChartKinds.h"
#include "ChartOptions.h"
#include "Context.h"
#include "DataFilter.h"
#include "Measures.h"
#include "SearchFilterBox.h"
#include "Settings.h"
#include "Trend.h"
#include "UserChart.h"

#include "ChartEngine/ChartSpec.h"

#include <QCoreApplication>

static QString tr(const char *text) { return QCoreApplication::translate("LTMConvert", text); }

static const QHash<int, QString> &
periods()
{
    static const QHash<int, QString> periods { { LTM_DAY, "day" }, { LTM_WEEK, "week" }, { LTM_MONTH, "month" }, { LTM_YEAR, "year" }, { LTM_TOD, "timeofday" }, { LTM_ALL, "all" } };
    return periods;
}

QString LTMConvert::period(int groupBy) { return periods().value(groupBy, "day"); }
int LTMConvert::groupBy(const QString &period) { return periods().key(period, LTM_DAY); }

// what a formula calls a metric or a field, or nothing if it can't
static QString
called(const DataFilter &known, const QString &symbol)
{
    const RideMetric *metric = RideMetricFactory::instance().rideMetric(symbol);
    const QString name = QString(metric ? metric->internalName() : symbol).replace(" ", "_");
    return known.rt.lookupMap.value(name) == symbol ? QString(name).remove("&#8482;") : QString(); // the parser knows BikeScore without its sign
}

// a time was in hours
static QString axisOf(const QString &units) { return units == "seconds" ? RideMetric::tr("hours") : units; }

// with the dates of the periods, which is the same for all
static QString
program(const QString &y, const QString &before = QString())
{
    return "{\n" + before + "    x { trend(date, $group); }\n    y { " + y + "; }\n}\n";
}

// the metric, and which of its series, that the curves had before they said so themselves
static void
oldPMC(QString &symbol, QString &of, QString &kind)
{
    for (const char *which : { "planned_", "expected_" }) {
        if (!symbol.startsWith(which)) continue;
        kind = QString(", ") + QString(which).chopped(1);
        symbol = symbol.mid(qstrlen(which));
    }
    of = symbol.endsWith("sts") || symbol.endsWith("atl") ? "sts" : symbol.endsWith("sb") ? "sb" : symbol.endsWith("lr") ? "rr" : "lts";
    static const QList<QPair<QString, QString>> scores {
        { "skiba", "skiba_bike_score" }, { "antiss", "antiss_score" }, { "atiss", "atiss_score" }, { "coggan", "coggan_tss" }, { "daniels", "daniels_points" },
        { "trimp", "trimp_points" }, { "work", "total_work" }, { "cp_", "skiba_cp_exp" }, { "wprime", "skiba_wprime_exp" }, { "distance", "total_distance" },
        { "triscore", "triscore" }
    };
    for (const auto &score : scores) {
        if (!symbol.startsWith(score.first)) continue;
        symbol = score.second;
        break;
    }
}

static QString
formula(Context *context, const MetricDetail &m)
{
    QString own = m.formula.trimmed();
    if (!own.endsWith(";") && !own.endsWith("}")) own += "\n;";

    // one that is a block already can't be in another
    DataFilter parsed(NULL, context, m.formula);
    if (!parsed.root() || parsed.root()->type != Leaf::Compound) own = "{ " + own + " }";

    // names of our own, that the formula does not use
    QString our = "ltm_";
    while (own.contains(our, Qt::CaseInsensitive)) our += "_";
    const QString xx = our + "x", yy = our + "y", ww = our + "w", n = our + "n", v = our + "v";

    // an average leaves out zeros, so they have no weight
    const QString rule = Trend::rules().value(m.formulaType, "average"), seconds = m.uunits == "seconds" ? "/3600" : "";
    const QString values = rule == "runningtotal" ? QString("cumsum(trend(%1, %2, $group, sum))").arg(yy, xx)
                                                  : QString("trend(%1, %2, $group, %3, %4)").arg(yy, xx, rule, ww);
    return program(QString("%1 > 0 ? %2 : 0").arg(n, values),
                   QString("    init { %1 <- 0; %2 <- 0; %3 <- 0; %4 <- 0; }\n").arg(xx, yy, ww, n) +
                   "    value " + own + "\n" +
                   "    activity {\n" +
                   QString("        %1[%2] <- Date;\n").arg(xx, n) +
                   QString("        %1 <- value();\n").arg(v) +
                   QString("        %1[%2] <- %3%4;\n").arg(yy, n, v, seconds) +
                   QString("        %1[%2] <- Duration*bool(%3<>0);\n").arg(ww, n, v) +
                   QString("        %1 <- %1+1;\n").arg(n) +
                   "    }\n");
}

bool
LTMConvert::curve(Context *context, const MetricDetail &m, GenericSeriesInfo &series, QString &why)
{
    const DataFilter known(NULL, context);
    const QString unnamed = tr("it is not a metric that a formula can use");
    series = GenericSeriesInfo();
    bool filtered = true;

    switch (m.type) {
    case METRIC_DB:
    case METRIC_META: {
        const QString name = called(known, m.symbol);
        if (name.isEmpty()) { why = unnamed; return false; }
        const RideMetric *metric = RideMetricFactory::instance().rideMetric(m.symbol);
        const bool seconds = metric && metric->isTime();

        // one with the units of its metric is as a new curve is, and a time has an axis of times
        const QStringList usual = metric ? QStringList { metric->units(true), metric->units(false), "seconds", "hours", RideMetric::tr("seconds"), RideMetric::tr("hours") } : QStringList();
        const bool same = metric && (m.uunits.isEmpty() || usual.mid(0, seconds ? -1 : 2).contains(m.uunits));
        if (same) series = ChartKind::curve(true, name, "$group", QStringList());
        else series.string1 = program(QString("trend(%1, $group)%2").arg(name, seconds ? "/3600" : ""));
        break;
    }

    case METRIC_PM:
    case METRIC_STRESS: {
        QString symbol = m.symbol, of = QStringList({ "sts", "lts", "sb", "rr" }).value(m.stressType % 4), kind = QStringList({ "", ", planned", ", expected" }).value(m.stressType / 4);
        if (m.type == METRIC_PM) oldPMC(symbol, of, kind);
        const QString name = called(known, symbol);
        if (name.isEmpty()) { why = unnamed; return false; }
        series.string1 = program(QString("trend(pmc(%1, %2%3), pmc(%1, date), $group, %4)").arg(name, of, kind, m.uunits == "Ramp" ? "sum" : "average"));
        break;
    }

    case METRIC_ESTIMATE: {
        static const QHash<int, QString> which { { ESTIMATE_WPRIME, "w'" }, { ESTIMATE_CP, "cp" }, { ESTIMATE_FTP, "ftp" }, { ESTIMATE_PMAX, "pmax" }, { ESTIMATE_EI, "ei" }, { ESTIMATE_VO2MAX, "vo2max" } };
        const QString of = m.estimate == ESTIMATE_BEST ? QString::number(m.estimateDuration * m.estimateDuration_units) : which.value(m.estimate, "cp"), kg = m.wpk ? ", perkg" : "";
        // Each has its first day and its last. By day it is there for all of those between, and for longer an average is of the first
        series.string1 = program("daily ? v[at]*bool(is>0) : trend(v[at], d[at], $group, average)",
                                 "    finalise {\n"
                                 "        v <- estimates(" + m.model + ", " + of + kg + ");\n"
                                 "        d <- estimates(" + m.model + ", date" + kg + ");\n"
                                 "        n <- length(v);\n"
                                 "        days <- trend(date, day);\n"
                                 "        daily <- length(trend(date, $group)) = length(days);\n"
                                 "        if (daily) {\n"
                                 "            at <- sapply(days, lowerbound(d, x));\n"
                                 "            at <- at + bool(at<0)*(n+1);\n"
                                 "            v <- c(v, 0);\n"
                                 "            d <- c(d, 0);\n"
                                 "            is <- bool(d[at]=days) + bool(at-2*floor(at/2)=1);\n"
                                 "        } else {\n"
                                 "            at <- seq(0, n-2, 2);\n"
                                 "        }\n"
                                 "    }\n");
        break;
    }

    case METRIC_BEST:
        series.string1 = program(QString("trend(bests(%1, %2), bests(date), $group, peak)").arg(RideFile::symbolForSeries(m.series)).arg(m.duration * m.duration_units));
        break;

    case METRIC_FORMULA:
        series.string1 = formula(context, m);
        break;

    case METRIC_D_MEASURE: {
        // by its place in the list, as it is saved
        const Measures *measures = context->athlete->measures;
        const QString group = measures->getGroupSymbols().value(m.measureGroup), field = group.isEmpty() ? QString() : measures->getFieldSymbols(m.measureGroup).value(m.measureField);
        if (field.isEmpty()) { why = tr("there is no such measure"); return false; }
        series.string1 = program(QString("trend(measures(\"%1\", \"%2\", readings, units), measures(\"%1\", \"date\", readings), $group, average)").arg(group, field));
        filtered = false;
        break;
    }

    case METRIC_BANISTER: {
        const QString load = called(known, m.symbol), perf = called(known, m.perfSymbol.isEmpty() ? "power_index" : m.perfSymbol);
        if (load.isEmpty() || perf.isEmpty()) { why = unnamed; return false; }
        series.string1 = program(QString("trend(banister(%1, %2, %3), banister(%1, %2, date), $group, average)").arg(load, perf, QStringList({ "shortload", "longload", "perf", "cp" }).value(m.stressType, "perf")));
        filtered = false;
        break;
    }

    case METRIC_PERFORMANCE: {
        const QString kinds = QString(m.tests ? ", tests" : "") + (m.perfs ? ", weekly" : "") + (m.submax ? ", submaximal" : "");
        series.string1 = program(QString("trend(performances(index%1), performances(date%1), $group, average)").arg(kinds));
        break;
    }

    default:
        why = tr("it is of a kind there is no more");
        return false;
    }

    // it never applied to what is not of activities
    if (filtered && !SearchFilterBox::isNull(m.datafilter)) series.filter = m.datafilter;

    // what it is called, unless that is as a new one would be
    series.xname = tr("Date");
    const QString name = m.uname.isEmpty() ? m.name : m.uname;
    if (!name.isEmpty() && name != series.name) {
        series.name = name;
        series.nameis = "";
    }
    if (series.yis.isEmpty()) series.yname = m.uunits.isEmpty() ? series.name : axisOf(m.uunits);

    // and how it is drawn. A line never had the periods with nothing in them
    series.colorfollows = series.drawfollows = false;
    series.color = m.penColor.name();
    series.draw = m.curveStyle == QwtPlotCurve::Steps || m.curveStyle == QwtPlotCurve::Sticks ? GC_CHART_BAR : m.curveStyle == QwtPlotCurve::Dots ? GC_CHART_SCATTER : GC_CHART_LINE;
    series.symbol = m.symbolStyle == QwtSymbol::NoSymbol ? 0 : m.symbolStyle == QwtSymbol::Rect ? 2 : 1;
    series.size = qMax(1.0, round(appsettings->value(NULL, GC_LINEWIDTH, 0.5*dpiXFactor).toDouble()));
    series.fill = m.fillCurve && series.draw == GC_CHART_LINE;
    series.datalabels = series.barlabels = m.labels;
    series.skipzeros = true;
    series.gaps = m.ignoreZeros || m.type == METRIC_ESTIMATE || m.type == METRIC_BANISTER || m.type == METRIC_D_MEASURE;
    if (m.curveStyle == QwtPlotCurve::Dots && m.symbolStyle == QwtSymbol::NoSymbol) { // there is only what is on top of it
        series.draw = GC_CHART_LINE;
        series.line = Qt::NoPen;
    }

    // and what is on top of it
    static const QHash<int, int> trends { { 1, GenericSeriesInfo::Linear }, { 2, GenericSeriesInfo::Quadratic }, { 3, GenericSeriesInfo::Moving }, { 4, GenericSeriesInfo::Mean } };
    if (!m.stack) { // there never was anything on those
        series.trendline = trends.value(m.trendtype, GenericSeriesInfo::NoTrend);
        series.highest = qMax(0, m.topN);
        series.lowest = qMax(0, m.lowestN);
        series.outliers = qMax(0, m.topOut);
    }
    series.peaks = m.type == METRIC_STRESS || m.type == METRIC_PM;
    series.hidden = m.hidden;
    return true;
}

QStringList
LTMConvert::chart(Context *context, const LTMSettings &from, GenericChartInfo &chart, QList<GenericSeriesInfo> &all, QList<GenericAxisInfo> &axes)
{
    QStringList without;
    chart = GenericChartInfo();
    chart.kind = "trend";
    chart.title = from.name;
    chart.pagefilter = true;
    chart.events = from.events;
    chart.today = true;
    chart.orientation = Qt::Vertical;
    chart.bgcolor = StandardColor(CTRENDPLOTBACKGROUND).name();
    chart.legendpos = from.legend ? ChartEngine::ChartSpec::Bottom : ChartEngine::ChartSpec::Nowhere;
    chart.parameters = ChartKind::find("trend", true).make().parameters;
    if (from.groupBy != LTM_WEEK) chart.values.insert("$group", period(from.groupBy));

    bool stacked = false;
    all.clear();
    for (const MetricDetail &m : from.metrics) {
        GenericSeriesInfo series;
        QString why;
        if (!curve(context, m, series, why)) {
            without << QString("%1: %2").arg(m.uname.isEmpty() ? m.symbol : m.uname, why);
            continue;
        }
        // curves are told apart by name
        const QString name = series.name;
        const auto taken = [&]() { return std::any_of(all.constBegin(), all.constEnd(), [&](const GenericSeriesInfo &other) { return other.name == series.name; }); };
        for (int n=2; taken(); n++) {
            series.name = QString("%1 (%2)").arg(name).arg(n);
            series.nameis = "";
        }
        stacked |= m.stack && series.draw == GC_CHART_BAR;
        all << series;
    }
    chart.type = stacked ? GC_CHART_STACK : GC_CHART_LINE;

    // Every y axis had zero on it, but for the third and the fourth. There was one for each of the units,
    // in the order they were drawn, which is those that are stacked from the last to the first and then the others
    QStringList units;
    const auto met = [&](const MetricDetail &m) { if (!units.contains(m.uunits)) units << m.uunits; };
    for (int i=from.metrics.count()-1; i>=0; i--) if (from.metrics[i].stack) met(from.metrics[i]);
    for (const MetricDetail &m : from.metrics) if (!m.stack) met(m);
    QStringList fitted;
    for (const QString &unit : units.mid(2, 2)) fitted << axisOf(unit);
    axes = UserChart::axesOf(all, {}, true);
    for (GenericAxisInfo &axis : axes) {
        if (axis.orientation == Qt::Vertical) axis.zero = !fitted.contains(axis.name);
        else axis.type = from.groupBy == LTM_TOD ? GenericAxisInfo::CONTINUOUS : GenericAxisInfo::DATERANGE;
    }
    return without;
}
