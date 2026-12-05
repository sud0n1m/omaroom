#include <QFile>
#include <cmath>
#include <QJSEngine>
#include <QtTest>
#include "zc/video_budget.h"
#include "speakerpriority.h"

class GalleryLayoutTest : public QObject {
  Q_OBJECT
private slots:
  void fitting_data() {
    QTest::addColumn<int>("count"); QTest::addColumn<int>("width");
    for (int n=1;n<=25;++n)
      for (int width:{1493,1113}) QTest::newRow(qPrintable(QString("%1-%2").arg(n).arg(width))) << n << width;
  }
  void fitting() {
    QFETCH(int,count); QFETCH(int,width);
    QFile file(QStringLiteral(OMAROOM_UI_SOURCE "/GalleryLayout.js"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJSEngine engine;
    QVERIFY(!engine.evaluate(QString::fromUtf8(file.readAll())).isError());
    auto fit=engine.globalObject().property("fitGrid");
    const auto result=fit.call({count,width,676,8,16.0/9});
    const int columns=result.property("columns").toInt(), rows=result.property("rows").toInt();
    const double w=result.property("width").toNumber(), h=result.property("height").toNumber();
    QCOMPARE(rows,(count+columns-1)/columns);
    QVERIFY(columns*w+(columns-1)*8<=width+0.001);
    QVERIFY(rows*h+(rows-1)*8<=676.001);
    QVERIFY(qAbs(w/h-16.0/9)<0.001);
    for (int c=1;c<=count;++c) {
      const int r=(count+c-1)/c;
      const double candidate=std::min((width-(c-1)*8.0)/c,(676-(r-1)*8.0)/r*16/9);
      QVERIFY(w+0.001>=candidate);
    }
    if (count==11) {
      QCOMPARE(columns,width==1493?4:3);
      QVERIFY(qAbs(w-(width==1493?367.25:289.777777))<0.01);
    }
    if (count==25 && width==1493) QCOMPARE(columns,5);
    QCOMPARE(fit.call({0,width,676,8,16.0/9}).property("width").toInt(),0);
    QCOMPARE(fit.call({11,0,0,8,16.0/9}).property("width").toInt(),0);
  }
  void exclusionAndSelfRemoval() {
    QFile file(QStringLiteral(OMAROOM_UI_SOURCE "/GalleryLayout.js"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJSEngine engine;
    QVERIFY(!engine.evaluate(QString::fromUtf8(file.readAll())).isError());
    auto people=engine.globalObject().property("galleryPeople");
    auto input=engine.evaluate("[{id:1,self:false},{id:2,self:true},{id:3,self:false}]");
    auto others=people.call({input,true});
    QCOMPARE(others.property("length").toInt(),2);
    QCOMPARE(others.property(0).property("id").toInt(),1);
    QCOMPARE(others.property(1).property("id").toInt(),3);
    QCOMPARE(people.call({input,false}).property("length").toInt(),3);
    QCOMPARE(people.call({engine.evaluate("[{id:2,self:true}]"),true}).property("length").toInt(),1);
    auto fit=engine.globalObject().property("fitExcluding");
    for (int width:{196,576,1416}) for (int n=1;n<=25;++n) for (bool chip:{false,true}) {
      const double dw=std::min(double(width)-30,chip?140.0:304.0), dh=chip?36:dw*9/16+32;
      const QRectF dock(width-dw-18,738-dh-18,dw,dh);
      auto d=engine.newObject(); d.setProperty("x",dock.x()); d.setProperty("y",dock.y());
      d.setProperty("width",dw); d.setProperty("height",dh);
      auto result=fit.call({n,width,738,8,16.0/9,d});
      auto tiles=result.property("tiles"); QCOMPARE(tiles.property("length").toInt(),n);
      QList<QRectF> seen;
      for (int i=0;i<n;++i) {
        auto t=tiles.property(i);
        const QRectF r(t.property("x").toNumber(),t.property("y").toNumber(),
                       t.property("width").toNumber(),t.property("height").toNumber());
        QVERIFY(r.width()>0); QVERIFY(qAbs(r.width()/r.height()-16.0/9)<0.001);
        QVERIFY(QRectF(0,0,width,738).adjusted(-0.001,-0.001,0.001,0.001).contains(r));
        QVERIFY(!r.intersects(dock.adjusted(-7.99,-7.99,7.99,7.99)));
        for (const auto& other:seen) QVERIFY(!other.intersects(r));
        seen.append(r);
      }
    }
    auto freeDock=engine.evaluate("({x:1000,y:800,width:180,height:70})");
    auto natural=fit.call({1,1200,900,8,16.0/9,freeDock});
    QVERIFY(!natural.property("reserved").toBool());
    QCOMPARE(natural.property("width").toNumber(),1200.0);
    auto shortRow=fit.call({5,1200,800,8,16.0/9,engine.evaluate("({x:1020,y:630,width:160,height:150})")});
    QVERIFY(!shortRow.property("reserved").toBool());
    QVERIFY(fit.call({1,1200,700,8,16.0/9,engine.evaluate("({x:880,y:470,width:290,height:200})")}).property("reserved").toBool());
  }
  void smallSelfCandidates() {
    QFile file(QStringLiteral(OMAROOM_UI_SOURCE "/GalleryLayout.js")); QVERIFY(file.open(QIODevice::ReadOnly));
    QJSEngine e; QVERIFY(!e.evaluate(QString::fromUtf8(file.readAll())).isError());
    auto fit=e.globalObject().property("fitSmallSelf");
    auto grid=e.globalObject().property("placedGrid");
    auto old=e.globalObject().property("fitExcluding");
    for (int width:{196,576,1416}) for (int n=1;n<=25;++n) for (bool chip:{false,true}) {
      const double dw=std::min(double(width)-36,chip?140.0:304.0), dh=chip?36:std::round(dw*9/16)+32;
      auto corner=e.newObject(); corner.setProperty("x",width-dw-18); corner.setProperty("y",738-dh-18);
      corner.setProperty("width",dw); corner.setProperty("height",dh);
      auto result=fit.call({n,width,738,8,16.0/9,corner,chip});
      auto natural=grid.call({n,width,738,8,16.0/9});
      auto centered=grid.call({n+1,width,738,8,16.0/9});
      auto slotGrid=e.globalObject().property("placedSelfGrid").call({n,width,738,8,16.0/9});
      QCOMPARE(slotGrid.property("width").toNumber(),centered.property("width").toNumber());
      QCOMPARE(slotGrid.property("height").toNumber(),centered.property("height").toNumber());
      auto previous=old.call({n,width,738,8,16.0/9,corner});
      const double w=result.property("width").toNumber();
      if (n==1 || chip) {
        QCOMPARE(w,natural.property("width").toNumber());
        QCOMPARE(result.property("kind").toString(),"overlay");
        QCOMPARE(result.property("dock").property("x").toNumber(),corner.property("x").toNumber());
      } else {
        QCOMPARE(w,std::max(slotGrid.property("width").toNumber(),previous.property("width").toNumber()));
        if (qAbs(slotGrid.property("width").toNumber()-previous.property("width").toNumber())<0.000001)
          QCOMPARE(result.property("kind").toString(),"slot");
      }
      auto rect=[](QJSValue v) { return QRectF(v.property("x").toNumber(),v.property("y").toNumber(),v.property("width").toNumber(),v.property("height").toNumber()); };
      if (n>=2) {
        const int columns=slotGrid.property("columns").toInt();
        const int lastRow=n/columns;
        const double gridRight=rect(centered.property("tiles").property(columns-1)).right();
        QVERIFY(qAbs(rect(slotGrid.property("tiles").property(n)).right()-gridRight)<0.000001);
        for (int i=0;i<=n;++i) {
          const auto aligned=rect(slotGrid.property("tiles").property(i));
          const auto original=rect(centered.property("tiles").property(i));
          QCOMPARE(aligned.size(),original.size()); QCOMPARE(aligned.y(),original.y());
          if (i/columns!=lastRow) QCOMPARE(aligned,original);
          if (i%columns && i/columns==lastRow)
            QVERIFY(qAbs(aligned.left()-rect(slotGrid.property("tiles").property(i-1)).right()-8)<0.000001);
        }
      }
      const auto dock=rect(result.property("dock"));
      auto tiles=result.property("tiles"); QCOMPARE(tiles.property("length").toInt(),n);
      for (int i=0;i<n;++i) {
        const auto tile=rect(tiles.property(i));
        QVERIFY(QRectF(0,0,width,738).adjusted(-0.001,-0.001,0.001,0.001).contains(tile));
        if (n>=2 && !chip) QVERIFY(!tile.intersects(dock));
        for (int j=0;j<i;++j) QVERIFY(!tile.intersects(rect(tiles.property(j))));
        if (result.property("kind").toString()=="slot") QCOMPARE(tile,rect(slotGrid.property("tiles").property(i)));
      }
      if (result.property("kind").toString()=="slot") {
        auto slot=rect(slotGrid.property("tiles").property(n));
        QVERIFY(slot.adjusted(-0.001,-0.001,0.001,0.001).contains(dock));
        QCOMPARE(dock.bottomRight(),slot.bottomRight());
        QCOMPARE(dock.width(),std::min({slot.width(),304.0,double(width)-36}));
        QVERIFY(qAbs(dock.width()/dock.height()-16.0/9)<0.000001);
      }
      if (width==1416 && !chip && (n==1 || n==5 || n==12))
        qInfo().nospace()<<"gallery-widths others="<<n<<" round5="<<previous.property("width").toNumber()<<" round6="<<w;
    }
  }
  void speakerPriority() {
    SpeakerPriority p;
    QCOMPARE(p.speaking(5,1,0),-1); QCOMPARE(p.priority,5U);      // first speaker: at once
    QCOMPARE(p.speaking(1,1,100),-1); QCOMPARE(p.priority,5U);    // self never takes priority
    QCOMPARE(p.speaking(9,1,1000),2500);                          // candidate
    QVERIFY(!p.promote(2000));
    QCOMPARE(p.speaking(5,1,2200),-1);                            // interjection over
    QVERIFY(!p.promote(3600)); QCOMPARE(p.priority,5U);
    QCOMPARE(p.speaking(9,1,4000),2500);
    QCOMPARE(p.speaking(0,1,5000),-1);                            // silence cancels
    QVERIFY(!p.promote(6600)); QCOMPARE(p.priority,5U);
    QCOMPARE(p.speaking(9,1,7000),2500);
    QCOMPARE(p.speaking(9,1,8000),1500);                          // repeated report keeps the start time
    QVERIFY(p.promote(9500)); QCOMPARE(p.priority,9U);
    QCOMPARE(p.speaking(9,1,9600),-1);
    // Speakers rotating faster than the hold never re-rank the budget.
    for (int i=0;i<20;++i) { p.speaking(2+i%3,1,10000+i*2000); QVERIFY(!p.promote(10000+i*2000+1999)); }
    QCOMPARE(p.priority,9U);
    p.reset(); QCOMPARE(p.priority,0U);
  }
  void paging() {
    QFile file(QStringLiteral(OMAROOM_UI_SOURCE "/GalleryLayout.js"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJSEngine engine;
    QVERIFY(!engine.evaluate(QString::fromUtf8(file.readAll())).isError());
    auto people=engine.newArray(100);
    for (int i=0;i<100;++i) { auto p=engine.newObject(); p.setProperty("id",i+2); people.setProperty(i,p); }
    auto pages=engine.globalObject().property("pageCount"), page=engine.globalObject().property("galleryPage");
    QCOMPARE(pages.call({100,49}).toInt(),3);
    QCOMPARE(pages.call({49,49}).toInt(),1);
    QCOMPARE(pages.call({0,49}).toInt(),1);
    QCOMPARE(pages.call({100,0}).toInt(),1);  // no limit
    auto slice=[&](int index,int perPage) { return page.call({people,index,perPage}); };
    QCOMPARE(slice(0,49).property("length").toInt(),49);
    QCOMPARE(slice(0,49).property(0).property("id").toInt(),2);
    QCOMPARE(slice(1,49).property(0).property("id").toInt(),51);
    QCOMPARE(slice(2,49).property("length").toInt(),2);   // 100 = 49 + 49 + 2
    QCOMPARE(slice(9,49).property(0).property("id").toInt(),100);  // clamped to the last page
    QCOMPARE(slice(-3,25).property(0).property("id").toInt(),2);   // clamped to the first
    QCOMPARE(slice(0,0).property("length").toInt(),100);
  }
  void budget() {
    for (int n=1;n<=24;++n) {
      std::vector<zc::VideoBudgetTile> input;
      for (int i=1;i<=n;++i) input.push_back({unsigned(i),720,1000U+unsigned(i),i==1});
      auto result=zc::allocate_video_budget(input);
      unsigned cost=0, high=0;
      for (const auto& tile:result) {
        QVERIFY(tile.requested>=90 && tile.requested<=720);
        cost+=tile.requested*tile.requested/8100;
        high+=tile.requested>360;
      }
      QVERIFY(cost<=80); QVERIFY(high<=1);
      QCOMPARE(result.front().id,1U);
      if (n>1) QCOMPARE(result[1].id,unsigned(n));
      QCOMPARE(result.size(),input.size());
    }
    std::vector<zc::VideoBudgetTile> input;
    for (unsigned i=1;i<=10;++i) input.push_back({i,360,1000,i==10});
    const auto result=zc::allocate_video_budget(input);
    QCOMPARE(result.front().id,10U);
    QCOMPARE(result.front().requested,360U);
    for (const auto& tile:result) QVERIFY(tile.requested>=180);
  }
  void learnedBudget() {
    // 2026-12-04: eight remote tiles, the SDK refused a 90p newcomer with
    // 4x360p + 2x180p admitted. One refusal must cost a 360p stream.
    std::vector<zc::VideoBudgetTile> input;
    for (unsigned i=1;i<=8;++i) input.push_back({i,360,1000,i==1});
    auto spend=[](const std::vector<zc::VideoBudgetTile>& tiles,uint32_t level) {
      unsigned cost=0, count=0;
      for (const auto& tile:tiles) { cost+=tile.requested*tile.requested/8100; count+=tile.requested==level; }
      return std::pair{cost,count};
    };
    QCOMPARE(spend(zc::allocate_video_budget(input),360).second,4U);
    zc::VideoCapacity capacity;
    QVERIFY(capacity.shrink(1000));
    QCOMPARE(capacity.units,68);
    const auto squeezed=zc::allocate_video_budget(input,capacity.units);
    QCOMPARE(spend(squeezed,360).second,3U);
    QVERIFY(spend(squeezed,360).first<=68U);
    QCOMPARE(squeezed.front().id,1U);  // the speaker keeps 360p
    QCOMPARE(squeezed.front().requested,360U);
    // Refusals within kShrinkMs are the same crunch; later ones shrink again.
    QVERIFY(!capacity.shrink(5999));
    QVERIFY(capacity.shrink(6000));
    QCOMPARE(capacity.units,56);
    for (int64_t t=20000;t<100000;t+=6000) capacity.shrink(t);
    QCOMPARE(capacity.units,zc::VideoCapacity::kFloor);
    // Growth needs a quiet minute per step, up to the default.
    QVERIFY(!capacity.grow(capacity.changed_ms+59999));
    QVERIFY(capacity.grow(capacity.changed_ms+60000));
    QCOMPARE(capacity.units,zc::VideoCapacity::kFloor+zc::VideoCapacity::kStep);
    for (int i=0;i<10;++i) capacity.grow(capacity.changed_ms+60000);
    QCOMPARE(capacity.units,zc::kVideoBudgetUnits);
    QVERIFY(!capacity.grow(capacity.changed_ms+600000));
    capacity.shrink(1); capacity.reset();
    QCOMPARE(capacity.units,zc::kVideoBudgetUnits);
  }
};
QTEST_GUILESS_MAIN(GalleryLayoutTest)
#include "gallery_layout_test.moc"
