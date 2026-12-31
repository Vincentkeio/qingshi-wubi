// Standalone. No service, keyboard, registry or user dictionary needed.
#include "../weasel/include/CandidateOrders.h"
#include <cassert>
#include <iostream>

int main() {
  qingshi::CandidateOrders menus;
  size_t index = 0;
  menus.Update(1, {2, 0, 1, 3}, "1;'");
  assert(menus.Resolve(1, ' ', index) && index == 2);
  assert(menus.Resolve(1, '1', index) && index == 2);
  assert(menus.Resolve(1, '2', index) && index == 0);
  assert(menus.Resolve(1, ';', index) && index == 0);
  assert(menus.Resolve(1, '\'', index) && index == 1);
  assert(menus.Resolve(1, '4', index) && index == 3);
  assert(!menus.Resolve(1, '5', index));
  assert(!menus.Resolve(1, ',', index));
  assert(menus.Original(1, 0) == 2);

  menus.Update(2, {1, 0}, nullptr);
  assert(!menus.Resolve(2, ';', index));
  assert(menus.Resolve(2, '1', index) && index == 1);
  assert(menus.Resolve(1, '1', index) && index == 2);
  menus.Update(1, {}, nullptr);
  assert(!menus.Resolve(1, ' ', index));
  assert(!menus.Resolve(1, '1', index));
  assert(!menus.Resolve(1, ';', index));
  assert(menus.Original(1, 0) == 0);
  assert(menus.Original(2, 0) == 1);
  menus.Clear(2);
  assert(!menus.Resolve(2, '1', index));

  menus.Update(1, {1, 0}, "1;'");
  assert(!menus.Resolve(1, '\'', index));
  menus.Update(1, {1, 0}, "12");
  assert(!menus.Resolve(1, ';', index));
  menus.Reset();
  assert(!menus.Resolve(1, ' ', index));
  std::cout << "PASS candidate order, short menus, fallback and isolation\n";
}
