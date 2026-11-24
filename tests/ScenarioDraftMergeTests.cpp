#include "model/ScenarioDraftMerge.h"
#include "model/ScenarioDocument.h"

#include <QJsonArray>
#include <QtTest>

class ScenarioDraftMergeTests : public QObject
{
    Q_OBJECT
private slots:
    void twoViewsKeepIndependentAndUnknownFields();
    void identicalEditsDoNotConflict();
    void conflictPublishesNothing();
    void removalAndNullAreDifferent();
    void objectDeletionConflictsWithChildEdit();
    void arraysRemainAtomic();
    void conflictPathsAreEscapedAndDeterministic();
    void independentEditsAreOrderInvariant();
    void differentBasesCannotTurnPendingEditsIntoAcceptedRevisions();
    void removingAndAddingLargeFieldsIsOrderInvariant();
    void parentConflictsNormalizeAcrossAllViewOrders();
    void invalidOrOversizedInputsPublishNothing();
};

void ScenarioDraftMergeTests::twoViewsKeepIndependentAndUnknownFields()
{
    const auto base = ScenarioDocument::newCoastalConfiguration();
    auto mine = base, other = base;
    mine.insert(QStringLiteral("title"), QStringLiteral("New coast"));
    other.insert(QStringLiteral("provider_extension"), QJsonObject{{"future", QJsonArray{1, 2, 3}}});
    QJsonObject merged;
    QString error;
    QVERIFY2(ScenarioDraftMerge::merge(base, {{base, mine}, {base, other}}, merged, nullptr, &error), qPrintable(error));
    QCOMPARE(merged.value("title"), mine.value("title"));
    QCOMPARE(merged.value("provider_extension"), other.value("provider_extension"));
    auto retained = merged;
    retained.remove("title");
    retained.remove("provider_extension");
    QCOMPARE(retained, base);
}

void ScenarioDraftMergeTests::identicalEditsDoNotConflict()
{
    const QJsonObject base{{"t", 1}}, changed{{"t", 2}};
    QJsonObject output;
    QStringList conflicts{QStringLiteral("old")};
    QVERIFY(ScenarioDraftMerge::merge(changed, {{base, changed}, {base, changed}}, output, &conflicts));
    QCOMPARE(output, changed);
    QVERIFY(conflicts.isEmpty());
}

void ScenarioDraftMergeTests::conflictPublishesNothing()
{
    const QJsonObject base{{"dt", 1}, {"end", 10}};
    const QJsonObject one{{"dt", 2}, {"end", 20}}, two{{"dt", 3}, {"end", 10}};
    const QJsonObject sentinel{{"published", "unchanged"}};
    auto output = sentinel;
    QStringList conflicts;
    QVERIFY(!ScenarioDraftMerge::merge(base, {{base, one}, {base, two}}, output, &conflicts));
    QCOMPARE(output, sentinel);
    QCOMPARE(conflicts, QStringList{QStringLiteral("/dt")});
}

void ScenarioDraftMergeTests::removalAndNullAreDifferent()
{
    const QJsonObject base{{"optional", 7}, {"other", true}};
    auto removed = base, nulled = base;
    removed.remove("optional");
    nulled.insert("optional", QJsonValue(QJsonValue::Null));
    QJsonObject output;
    QVERIFY(ScenarioDraftMerge::merge(base, {{base, removed}}, output));
    QVERIFY(!output.contains("optional"));
    QVERIFY(ScenarioDraftMerge::merge(base, {{base, nulled}}, output));
    QVERIFY(output.contains("optional") && output.value("optional").isNull());
    QStringList conflicts;
    QVERIFY(!ScenarioDraftMerge::merge(base, {{base, removed}, {base, nulled}}, output, &conflicts));
    QCOMPARE(conflicts, QStringList{QStringLiteral("/optional")});
}

void ScenarioDraftMergeTests::objectDeletionConflictsWithChildEdit()
{
    const QJsonObject base{{"raster", QJsonObject{{"path", "a.asc"}, {"sha", "a"}}}};
    const QJsonObject changed{{"raster", QJsonObject{{"path", "b.asc"}, {"sha", "b"}}}};
    QJsonObject output;
    QStringList conflicts;
    QVERIFY(!ScenarioDraftMerge::merge(changed, {{base, {}}}, output, &conflicts));
    QCOMPARE(conflicts, QStringList{QStringLiteral("/raster")});
}

void ScenarioDraftMergeTests::arraysRemainAtomic()
{
    const QJsonObject base{{"sources", QJsonArray{1, 2}}};
    const QJsonObject one{{"sources", QJsonArray{3, 2}}}, two{{"sources", QJsonArray{1, 4}}};
    QJsonObject output;
    QStringList conflicts;
    QVERIFY(!ScenarioDraftMerge::merge(one, {{base, two}}, output, &conflicts));
    QCOMPARE(conflicts, QStringList{QStringLiteral("/sources")});
}

void ScenarioDraftMergeTests::conflictPathsAreEscapedAndDeterministic()
{
    const QJsonObject base{{"a/b", QJsonObject{{"~x", 0}}}, {"z", 0}};
    const QJsonObject one{{"a/b", QJsonObject{{"~x", 1}}}, {"z", 1}};
    const QJsonObject two{{"a/b", QJsonObject{{"~x", 2}}}, {"z", 2}};
    QJsonObject output;
    QStringList conflicts;
    QVERIFY(!ScenarioDraftMerge::merge(base, {{base, one}, {base, two}}, output, &conflicts));
    QCOMPARE(conflicts, (QStringList{QStringLiteral("/a~1b/~0x"), QStringLiteral("/z")}));
}

void ScenarioDraftMergeTests::independentEditsAreOrderInvariant()
{
    const QJsonObject base{{"grid", QJsonObject{{"rows", 3}, {"columns", 4}}}, {"label", "old"}};
    auto one = base, two = base;
    one.insert("label", "new");
    two.insert("grid", QJsonObject{{"rows", 5}, {"columns", 4}});
    QJsonObject forward, reverse;
    QVERIFY(ScenarioDraftMerge::merge(base, {{base, one}, {base, two}}, forward));
    QVERIFY(ScenarioDraftMerge::merge(base, {{base, two}, {base, one}}, reverse));
    QCOMPARE(forward, reverse);
    QCOMPARE(forward.value("grid").toObject().value("rows"), QJsonValue(5));
}

void ScenarioDraftMergeTests::invalidOrOversizedInputsPublishNothing()
{
    const QJsonObject sentinel{{"unchanged", true}};
    auto output = sentinel;
    QVector<ScenarioDraftEdit> edits(ScenarioDraftMerge::MaximumEditors + 1);
    QVERIFY(!ScenarioDraftMerge::merge({}, edits, output));
    QCOMPARE(output, sentinel);
    QJsonObject nested{{"leaf", true}};
    for (int depth = 0; depth <= ScenarioDraftMerge::MaximumDepth; ++depth)
        nested = {{"next", nested}};
    QVERIFY(!ScenarioDraftMerge::merge({}, {{{}, nested}}, output));
    QCOMPARE(output, sentinel);
    const QJsonObject oversized{{"text", QString(ScenarioDraftMerge::MaximumDocumentBytes, QLatin1Char('x'))}};
    QVERIFY(!ScenarioDraftMerge::merge({}, {{{}, oversized}}, output));
    QCOMPARE(output, sentinel);
    // Each source fits, but their accepted independent changes do not.
    const QString large(ScenarioDraftMerge::MaximumDocumentBytes / 2, QLatin1Char('x'));
    QVERIFY(!ScenarioDraftMerge::merge({}, {{{}, {{"one", large}}}, {{}, {{"two", large}}}}, output));
    QCOMPARE(output, sentinel);
}

void ScenarioDraftMergeTests::differentBasesCannotTurnPendingEditsIntoAcceptedRevisions()
{
    const QJsonObject one{{"t", 1}}, two{{"t", 2}}, sentinel{{"untouched", true}};
    const ScenarioDraftEdit a{one, two}, b{two, one};
    for (const auto& edits : {QVector<ScenarioDraftEdit>{a, b}, QVector<ScenarioDraftEdit>{b, a}}) {
        auto output = sentinel;
        QStringList conflicts;
        QVERIFY(!ScenarioDraftMerge::merge(one, edits, output, &conflicts));
        QCOMPARE(output, sentinel);
        QCOMPARE(conflicts, QStringList{QStringLiteral("/t")});
    }
}

void ScenarioDraftMergeTests::removingAndAddingLargeFieldsIsOrderInvariant()
{
    const QString large(12 * 1024 * 1024, QLatin1Char('x'));
    const QJsonObject current{{"old", large}}, expected{{"new", large}};
    const ScenarioDraftEdit remove{current, {}}, add{{}, expected};
    QJsonObject forward, reverse;
    QVERIFY(ScenarioDraftMerge::merge(current, {remove, add}, forward));
    QVERIFY(ScenarioDraftMerge::merge(current, {add, remove}, reverse));
    QCOMPARE(forward, expected);
    QCOMPARE(reverse, expected);
}

void ScenarioDraftMergeTests::parentConflictsNormalizeAcrossAllViewOrders()
{
    const QJsonObject base{{"o", QJsonObject{{"x", 1}}}};
    const ScenarioDraftEdit a{base, {{"o", QJsonObject{{"x", 2}}}}};
    const ScenarioDraftEdit b{base, {{"o", QJsonObject{{"x", 3}}}}};
    const ScenarioDraftEdit c{base, {}};
    const QVector<ScenarioDraftEdit> views{a, b, c};
    const int orders[6][3]{{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (const auto& order : orders) {
        QJsonObject output;
        QStringList conflicts;
        QVERIFY(!ScenarioDraftMerge::merge(base, {views[order[0]], views[order[1]], views[order[2]]}, output, &conflicts));
        QCOMPARE(conflicts, QStringList{QStringLiteral("/o")});
    }
}

QTEST_GUILESS_MAIN(ScenarioDraftMergeTests)
#include "ScenarioDraftMergeTests.moc"
