#pragma once
#include "window_state.hpp"
#include <functional>
namespace host {
bool probe_mode();
bool probe_geometry(window::Placement&);
int native_shell(window::Placement&,window::Session&,bool smoke,bool live,std::function<bool()>);
void set_composition_material(bool);
}