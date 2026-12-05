#pragma once
#include "options.h"
#include "marker_geometry.h"
class CUserCmd;class CCSPlayerController;class C_CSPlayerPawn;
namespace mori::movement::pixelsurf
{
struct Status
{
    Marker marker;
    bool owns{},caught{},edge_found{},fault{};
    unsigned sequence{},surfaces{},intervals{},queries{},native_queries{};
    bool recovered_plan{},native_checked{},native_match{};
    float position_error{},velocity_error{};
    double milliseconds{},published_at{};
    double private_check_ms{},native_check_ms{},transport_ms{};
    unsigned refresh_attempts{},refresh_accepted{},refresh_queries{},refresh_result{},search_outcome{},admission_rejections{};
    double refresh_ms{};
    const char *reason="not active";
};
bool run(CUserCmd *,CCSPlayerController *,C_CSPlayerPawn *pawn,void *movement,unsigned actor,unsigned sequence,const Config &);
// RunLast / later CreateMove passes: the checked stream again, rebased on the cmd's current view (no native witness there)
bool republish(CUserCmd *,C_CSPlayerPawn *pawn,void *movement,unsigned actor,unsigned sequence);
void deactivate(CUserCmd *,C_CSPlayerPawn *pawn,void *movement);
void reset();
bool needs_release();
Status diagnostics();
}
