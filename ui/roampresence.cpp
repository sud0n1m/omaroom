#include "roampresence.h"

#include <dlfcn.h>
#include <cstdlib>

namespace omaroom {
namespace {
// Minimal Xlib ABI, resolved with dlsym so libX11 is not a link dependency.
struct ClassHint { char* res_name; char* res_class; };
using OpenDisplay = void* (*)(const char*);
using CloseDisplay = int (*)(void*);
using DefaultRoot = unsigned long (*)(void*);
using CreateSimple = unsigned long (*)(void*, unsigned long, int, int, unsigned, unsigned, unsigned, unsigned long, unsigned long);
using StoreName = int (*)(void*, unsigned long, const char*);
using SetClassHint = int (*)(void*, unsigned long, ClassHint*);
using DestroyWindow = int (*)(void*, unsigned long);
using Flush = int (*)(void*);
template <typename F> F sym(void* lib, const char* name) { return reinterpret_cast<F>(dlsym(lib, name)); }
}

RoamPresence::~RoamPresence() {
  set(false);
  if (lib_) dlclose(lib_);
}

bool RoamPresence::set(bool active, QString* error) {
  if (active == (window_ != 0)) return false;
  if (!active) {
    if (display_) {
      sym<DestroyWindow>(lib_, "XDestroyWindow")(display_, window_);
      sym<Flush>(lib_, "XFlush")(display_);
      sym<CloseDisplay>(lib_, "XCloseDisplay")(display_);
    }
    display_ = nullptr; window_ = 0;
    return true;
  }
  const char* x = std::getenv("DISPLAY");
  if (!x || !*x) { if (error) *error = QStringLiteral("no X display (DISPLAY unset); Roam cannot be told"); return false; }
  if (!lib_) lib_ = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
  if (!lib_) { if (error) *error = QStringLiteral("libX11.so.6 unavailable"); return false; }
  auto open = sym<OpenDisplay>(lib_, "XOpenDisplay");
  auto root = sym<DefaultRoot>(lib_, "XDefaultRootWindow");
  auto create = sym<CreateSimple>(lib_, "XCreateSimpleWindow");
  auto name = sym<StoreName>(lib_, "XStoreName");
  auto hint = sym<SetClassHint>(lib_, "XSetClassHint");
  if (!open || !root || !create || !name || !hint || !sym<DestroyWindow>(lib_, "XDestroyWindow") ||
      !sym<Flush>(lib_, "XFlush") || !sym<CloseDisplay>(lib_, "XCloseDisplay")) {
    if (error) *error = QStringLiteral("libX11 is missing required symbols");
    return false;
  }
  display_ = open(nullptr);
  if (!display_) { if (error) *error = QStringLiteral("cannot open X display %1").arg(QString::fromLocal8Bit(x)); return false; }
  // Never mapped: invisible to the compositor, still listed by XQueryTree.
  window_ = create(display_, root(display_), 0, 0, 1, 1, 0, 0, 0);
  name(display_, window_, "Meeting");
  char zoom[] = "zoom";
  ClassHint classHint{zoom, zoom};
  hint(display_, window_, &classHint);
  sym<Flush>(lib_, "XFlush")(display_);
  return true;
}

}  // namespace omaroom
