#pragma once
#include "pipewire_audio_graph.h"
#include <array>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
inline std::vector<std::string> probe_own_pipewire_graph() {
  int fds[2]; if (pipe2(fds,O_CLOEXEC)<0) return {"PipeWire graph probe: pipe failed"};
  posix_spawn_file_actions_t actions; posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions,fds[1],STDOUT_FILENO);
  posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,"/dev/null",O_WRONLY,0);
  char command[]="pw-dump"; char* argv[]={command,nullptr}; pid_t child;
  const int result=posix_spawnp(&child,command,&actions,nullptr,argv,environ);
  posix_spawn_file_actions_destroy(&actions); close(fds[1]);
  if (result) { close(fds[0]); return {"PipeWire graph probe: cannot launch pw-dump"}; }
  std::string json; std::array<char,8192> buf;
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
  bool complete=false;
  while (json.size()<8*1024*1024 && std::chrono::steady_clock::now()<deadline) {
    pollfd p{fds[0],POLLIN,0};
    if (poll(&p,1,100)<=0) continue;
    const auto n=read(fds[0],buf.data(),buf.size());
    if (n<=0) { complete=n==0; break; }
    json.append(buf.data(),static_cast<size_t>(n));
  }
  close(fds[0]); kill(child,SIGKILL); // bounded probe; reap even if pw-dump stalls after closing stdout
  int status=0; while (waitpid(child,&status,0)<0 && errno==EINTR) {}
  return complete?zc::detail::describe_audio_graph(json,getpid()):std::vector<std::string>{"PipeWire graph probe: timed out or graph exceeded 8 MiB"};
}
