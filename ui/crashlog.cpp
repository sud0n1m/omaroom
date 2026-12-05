#include "crashlog.h"
#include <atomic>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace omaroom::crashlog {
namespace {
static_assert(std::atomic<int>::is_always_lock_free);
std::atomic<int> logFd{-1}, directoryFd{-1}, sdkState{0}, sdkResult{0}, uiState{0};
std::atomic_flag handling=ATOMIC_FLAG_INIT;
constexpr int signals[]={SIGABRT,SIGSEGV,SIGBUS,SIGILL,SIGFPE};
struct sigaction previous[5]{};
bool installed=false;
void writeAll(int fd,const char* bytes,size_t size) {
  while (size) {
    const auto n=::write(fd,bytes,size);
    if (n<0 && errno==EINTR) continue;
    if (n<=0) return;
    bytes+=n; size-=static_cast<size_t>(n);
  }
}
char* number(char* out,unsigned long long value) {
  char digits[32]; unsigned count=0;
  do { digits[count++]=static_cast<char>('0'+value%10); value/=10; } while (value);
  while (count) *out++=digits[--count];
  return out;
}
void handler(int signal) {
  if (handling.test_and_set(std::memory_order_relaxed)) _exit(128+signal);
  const int log=logFd.load(std::memory_order_relaxed), directory=directoryFd.load(std::memory_order_relaxed);
  // No Qt, C++ allocation, stdio, locks, or callbacks here. In particular an
  // SDK thread may abort while the event-log mutex is owned by another thread.
  if (log>=0) fsync(log);
  timespec time{}; clock_gettime(CLOCK_REALTIME,&time);
  char name[128]="crash-"; char* end=number(name+6,static_cast<unsigned long long>(time.tv_sec));
  *end++='-'; end=number(end,static_cast<unsigned long long>(time.tv_nsec));
  *end++='-'; end=number(end,static_cast<unsigned long long>(getpid()));
  for (char c: {'.','t','x','t','\0'}) *end++=c;
  const int output=openat(directory,name,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
  if (output>=0) {
    char header[128]="signal="; auto* p=number(header+7,static_cast<unsigned>(signal));
    constexpr char stateLabel[]=" SDK state=";
    for (char c:stateLabel) if (c) *p++=c;
    p=number(p,static_cast<unsigned>(sdkState.load(std::memory_order_relaxed)));
    for (char c: " result=") if (c) *p++=c;
    p=number(p,static_cast<unsigned>(sdkResult.load(std::memory_order_relaxed)));
    for (char c: " UI state=") if (c) *p++=c;
    p=number(p,static_cast<unsigned>(uiState.load(std::memory_order_relaxed))); *p++='\n';
    writeAll(output,header,static_cast<size_t>(p-header));
    struct stat info{};
    if (log>=0 && fstat(log,&info)==0) {
      // Scan backwards to the last 50 complete or partial records. pread does
      // not disturb the append writer's offset. No arbitrary line-size limit.
      char buffer[4096]; off_t start=info.st_size, cursor=info.st_size;
      unsigned lines=0; bool found=false;
      while (cursor>0 && !found) {
        const off_t offset=cursor>4096?cursor-4096:0;
        const auto n=pread(log,buffer,static_cast<size_t>(cursor-offset),offset);
        if (n<=0) break;
        for (auto i=n;i>0;--i) if (buffer[i-1]=='\n' && offset+i<info.st_size && ++lines==50) {
          start=offset+i; found=true; break;
        }
        cursor=offset;
        if (!found) start=offset;
      }
      while (start<info.st_size) {
        const auto count=info.st_size-start>4096?4096:info.st_size-start;
        const auto n=pread(log,buffer,static_cast<size_t>(count),start);
        if (n<=0) break;
        writeAll(output,buffer,static_cast<size_t>(n)); start+=n;
      }
    }
    fsync(output); close(output);
  }
  // Preserve the original signal exit/core-dump semantics after writing.
  struct sigaction action{}; action.sa_handler=SIG_DFL; sigemptyset(&action.sa_mask);
  sigaction(signal,&action,nullptr); raise(signal);
}
}
bool install(const std::string& path,const std::string& directory) {
  uninstall();
  const int log=open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
  const int dir=open(directory.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
  if (log<0 || dir<0) { if (log>=0) close(log); if (dir>=0) close(dir); return false; }
  logFd=log; directoryFd=dir; handling.clear();
  struct sigaction action{}; action.sa_handler=handler; sigfillset(&action.sa_mask);
  for (unsigned i=0;i<5;++i) sigaction(signals[i],&action,&previous[i]);
  installed=true; return true;
}
void uninstall() {
  if (installed) for (unsigned i=0;i<5;++i) sigaction(signals[i],&previous[i],nullptr);
  installed=false;
  const int log=logFd.exchange(-1), dir=directoryFd.exchange(-1);
  if (log>=0) close(log);
  if (dir>=0) close(dir);
}
void state(int value) noexcept { uiState.store(value,std::memory_order_relaxed); }
void sdk_status(int status,int result) noexcept {
  sdkState.store(status,std::memory_order_relaxed); sdkResult.store(result,std::memory_order_relaxed);
}
}
