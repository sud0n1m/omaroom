#pragma once
namespace omaroom {
// SDK readiness is deliberately separate from identity/routing readiness.
constexpr bool joinLinkImmediately(bool enabled, bool validLink, bool signedIn) {
  return enabled && validLink && signedIn;
}
}
