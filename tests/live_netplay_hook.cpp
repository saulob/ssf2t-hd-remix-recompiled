// netplay_hook.cpp for the program with both the menus and the fights: a fight there runs the game's
// tasks and draws nothing.

#define __imp__base013_sub_8241CC08 ssf2t_live_net_active_base013
#define __imp__tu023_sub_8241D2E0 ssf2t_live_net_active_tu023
#include "netplay_hook.cpp"

#include "live_match.h"

namespace {

const np::Session* SessionOf(const FightRuntime<np::Base013Netplay>& runtime);
const np::Session* SessionOf(const FightRuntime<np::TitleUpdate023Netplay>& runtime);

// An explicit instantiation may name a private member, so the port needs no accessor for the test.
template <typename G, std::unique_ptr<np::Session> FightRuntime<G>::*kSession>
struct OpenSession {
  friend const np::Session* SessionOf(const FightRuntime<G>& runtime) { return (runtime.*kSession).get(); }
};
template struct OpenSession<np::Base013Netplay, &FightRuntime<np::Base013Netplay>::session_>;
template struct OpenSession<np::TitleUpdate023Netplay, &FightRuntime<np::TitleUpdate023Netplay>::session_>;

}  // namespace

bool ssf2t::test::OtherPlayerCanGuessOn(bool title_update) {
  const np::Session* session = title_update ? SessionOf(FightRuntime<np::TitleUpdate023Netplay>::Instance())
                                            : SessionOf(FightRuntime<np::Base013Netplay>::Instance());
  const np::RollbackCore* core = session ? session->core() : nullptr;
  if (!core) return false;
  // Told of every input before this frame, he stops at the depth of the rollback, his own inputs one delay further.
  const int32_t furthest = int32_t(core->config().max_rollback + 2 * core->config().input_delay);
  return np::FrameDiff(core->remote_wanted(), core->current_frame()) < furthest;
}
