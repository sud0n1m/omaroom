#include "chatlinkifier.h"
#include <QtTest>

class ChatLinkifierTest : public QObject {
  Q_OBJECT
 private slots:
  void escaping() {
    QCOMPARE(linkifyChat("<b>Hi</b> & \"you\"\n😂"),
             "&lt;b&gt;Hi&lt;/b&gt; &amp; &quot;you&quot;<br>😂");
    QCOMPARE(linkifyChat("https://example.com/?a=1&b=2\" onclick=\"bad"),
             "<a href=\"https://example.com/?a=1&amp;b=2\">https://example.com/?a=1&amp;b=2</a>&quot; onclick=&quot;bad");
  }
  void punctuationAndMultipleLinks() {
    QCOMPARE(linkifyChat("(https://example.com).,! ? www.example.org!"),
             "(<a href=\"https://example.com\">https://example.com</a>).,! ? <a href=\"https://www.example.org\">www.example.org</a>!");
  }
  void schemes() {
    const QString unsafe = "file:///tmp/a javascript:alert(1) custom://www.example.com javascript:https://example.com";
    QCOMPARE(linkifyChat(unsafe), unsafe);
    QCOMPARE(linkifyChat("https://"), "https://");
    QVERIFY(linkifyChat("HTTP://example.com").contains("<a href="));
  }
  void unicode() {
    const QString message = QString::fromUtf8("You were too fast for me. 😂 Thanks Alex!");
    QCOMPARE(linkifyChat(message), message);
    QCOMPARE(linkifyChat(message + " https://example.com"),
             message + " <a href=\"https://example.com\">https://example.com</a>");
  }
};
QTEST_GUILESS_MAIN(ChatLinkifierTest)
#include "chatlinkifier_test.moc"
