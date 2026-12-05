#include "eventlog.h"
#include "crashlog.h"
#include <QCoreApplication>
#include <cstdlib>
#include <thread>
#include <pthread.h>
#include <sys/prctl.h>
#include <sys/resource.h>
int main(int argc,char** argv) {
  QCoreApplication app(argc,argv);
  // This helper aborts on purpose. RLIMIT_CORE=0 alone does not stop a pipe
  // core_pattern (systemd-coredump) from journaling the crash, which makes the
  // desktop crash watcher announce every test run; non-dumpable skips it.
  rlimit limit{0,0}; setrlimit(RLIMIT_CORE,&limit);
  prctl(PR_SET_DUMPABLE,0);
  EventLog log;
  if (!log.open(QString::fromLocal8Bit(argv[1]))) return 2;
  log.write("app","Omaroom starting, fake backend");
  std::thread sdk([&] {
    pthread_setname_np(pthread_self(),"zc-sdk-test");
    for (int i=0;i<61;++i) log.write("sdk",QString("record-%1 access_token=DO_NOT_LEAK zak=HIDDEN").arg(i));
    omaroom::crashlog::state(5);
    omaroom::crashlog::sdk_status(5,2);
    std::abort();
  });
  sdk.join();
}
