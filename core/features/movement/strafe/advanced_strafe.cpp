#include "advanced_strafe.h"
#include "../shared/feature_api.h"
#include "../shared/trick_common.h"
#include "../shared/physics/native.h"
#include "../shared/physics/command.h"
#include "../../prediction/run_command_trial.h"
#include "../../../config/variables.h"
#include "../../../../valve/functions/entity_system.h"
#include <array>
#include <cstring>
#include <vector>
#include "../../../../valve/structs/c_user_cmd.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

// the protobuf surface Controller writes (CUserCmd button_states / base / subtick steps, bhop::fraction / add), recorded
// into Output; apply() writes Output into the raw CUserCmd
namespace movement::advanced_strafe
{
inline constexpr std::uint64_t IN_SPEED=IN_SPRINT;
struct Step
{
    float when{},forward{},left{},yaw{};
    bool has_yaw{};
    void set_when(float v){when=v;}
    void set_analog_forward_delta(float v){forward=v;}
    void set_analog_left_delta(float v){left=v;}
    void set_yaw_delta(float v){yaw=v;has_yaw=true;}
};
struct Output
{
    int base_steps{};
    Step steps[32]{};
    int count{};
    bool move_set{};
    float forward{},left{};
};
struct Angles {float yaw_{};float y() const {return yaw_;}};
struct Base
{
    Output *out{};
    Angles angles;
    int subtick_moves_size() const {return out->base_steps+out->count;}
    Step *add_subtick_moves()
    {
        if(out->base_steps+out->count>=32)return nullptr;
        out->steps[out->count]={};
        return &out->steps[out->count++];
    }
    void set_forwardmove(float v){out->move_set=true;out->forward=v;}
    void set_leftmove(float v){out->move_set=true;out->left=v;}
    const Angles &viewangles() const {return angles;}
};
struct Proto
{
    Base b;
    Base *mutable_base(){return &b;}
    const Base &base() const {return b;}
};
struct Cmd
{
    struct {std::uint64_t buttonstate1{},buttonstate2{},buttonstate3{};} button_states;
    Proto cmd;
};
using CUserCmd=Cmd;
// add without a swap loop (apply() sorts the real steps, stable: same order)
namespace bhop
{
inline float fraction(int step, int ticks)
{
    return float(step) / float(ticks);
}
inline Step *add(Cmd &command, float when)
{
    auto *base = command.cmd.mutable_base();
    if (base->subtick_moves_size() >= 32) return nullptr;
    auto *step = base->add_subtick_moves();
    if (!step) return nullptr;
    step->set_when(when);
    return step;
}
}

// air strafer + air stuck: the caller supplies the live movement inputs and the native prediction lifecycle
struct Vector
{
    float x{}, y{}, z{};
    Vector() = default;
    Vector(float x, float y, float z = 0) : x(x), y(y), z(z) {}
    float Length() const { return std::sqrt(x*x+y*y+z*z); }
    float Length2d() const { return std::sqrt(x*x+y*y); }
    float Dot(const Vector &v) const { return x*v.x+y*v.y+z*v.z; }
    Vector operator*(float f) const { return {x*f,y*f,z*f}; }
    Vector &operator*=(float f) { x*=f;y*=f;z*=f;return *this; }
    Vector &operator/=(float f) { x/=f;y/=f;z/=f;return *this; }
    Vector &operator+=(Vector v) { x+=v.x;y+=v.y;z+=v.z;return *this; }
};
struct Vector2D { float x{}, y{}; Vector2D(float x=0,float y=0):x(x),y(y){} };
namespace Math
{
inline constexpr float pi=3.14159265358979323846f;
inline float Rad2Deg(float r) { return r*(180.f/pi); }
inline float Deg2Rad(float d) { return d*(pi/180.f); }
}
inline constexpr unsigned FL_ONGROUND=1,FL_DUCKING=2;
struct Input
{
    Vector velocity, abs_velocity;
    unsigned flags{};
    std::uint64_t previous_buttons{};
    float previous_forward{}, previous_left{}, max_speed{}, surface_friction{}, stamina{};
    float weapon_max_speed[2]{}, gravity_scale{}, yaw{};
    float sv_maxspeed{}, air_max_wishspeed{}, air_accel{}, gravity{}, stamina_recovery{};
    int weapon_mode{};
    bool quantize{}, enable_bunnyhopping{}, jumping{};
};
class Controller
{
    std::uint64_t last_buttons{},last_pressed{};
    bool side_switch{},m_bShouldStuck{};
    static void set_button(CUserCmd &cmd,std::uint64_t button,bool pressed)
    {
        auto &b=cmd.button_states;
        const auto changed=(b.buttonstate1^(pressed?button:0))&button;
        b.buttonstate3|=b.buttonstate2&changed;
        b.buttonstate2^=changed;b.buttonstate1^=changed;
    }
public:
    void reset() { *this={}; }
    void run(CUserCmd &cmd,const Input &in)
    {
        if ((in.flags&FL_ONGROUND)&&!in.jumping) return;
        if (cmd.button_states.buttonstate1 & IN_SPEED) { m_bShouldStuck=true;return; }
	auto base = cmd.cmd.mutable_base();
	const auto buttons = cmd.button_states.buttonstate1;

	const int ticks = std::clamp(32 - base->subtick_moves_size(), 0, 32);
	if (!ticks)
		return;


	auto check_button = [&](uint64_t button, uint64_t opposite) {
		if (!(buttons & button))
			last_pressed &= ~button;
		else if (!(last_buttons & button) || !(last_pressed & opposite))
			last_pressed = (last_pressed & ~opposite) | button;
	};

	check_button(IN_MOVELEFT, IN_MOVERIGHT);
	check_button(IN_MOVERIGHT, IN_MOVELEFT);
	check_button(IN_FORWARD, IN_BACK);
	check_button(IN_BACK, IN_FORWARD);
	last_buttons = buttons;

	const auto previous_buttons = in.previous_buttons;
	Vector2D last_move((previous_buttons & (IN_FORWARD | IN_BACK)) ? in.previous_forward : 0.f, (previous_buttons & (IN_MOVELEFT | IN_MOVERIGHT)) ? in.previous_left : 0.f);

	float yaw = 0.f;

		float offset = 0.f;
		if (last_pressed & IN_MOVELEFT)
			offset = 90.f;
		else if (last_pressed & IN_MOVERIGHT)
			offset = -90.f;

		if (last_pressed & IN_FORWARD)
			offset *= 0.5f;
		else if (last_pressed & IN_BACK)
			offset = -offset * 0.5f + 180.f;

		yaw = std::remainderf(in.yaw + offset, 360.f);
	
	const int weapon_mode = in.weapon_mode;
	float move_speed = (std::min)(in.sv_maxspeed, 260.f);

	if (in.max_speed > 0.f)
		move_speed = (std::min)(move_speed, in.max_speed);

	move_speed = (std::min)(move_speed, in.weapon_max_speed[weapon_mode >= 0 && weapon_mode < 2 ? weapon_mode : 0]);
	if ((in.flags & FL_DUCKING) || (buttons & IN_DUCK))
		move_speed *= 0.34f;

	const float air_max_wishspeed = in.air_max_wishspeed;
	const float air_accel = in.air_accel;
	const float gravity = in.gravity * in.gravity_scale;
	const float stamina_recovery = in.stamina_recovery;
	const bool quantize = in.quantize;

	Vector velocity = in.velocity;
	if ((in.flags & FL_ONGROUND) && !in.enable_bunnyhopping) {
		const float limit = in.max_speed * 1.1f;
		const float speed = velocity.Length();
		if (limit > 0.f && speed > limit)
			velocity *= limit / speed;
	}

	float surface_friction = in.surface_friction;
	float stamina = in.stamina;
	float last_yaw_delta = 0.f;

	int i = 0;
	for (; i < ticks; ++i) {
		const float when = bhop::fraction(i, ticks);
		const float next_when = bhop::fraction(i + 1, ticks);
		const float frame_time = (std::nearbyint(next_when * 64.f) - std::nearbyint(when * 64.f)) / 4096.f;
		const float stamina_scale = std::clamp(1.f - stamina / 100.f, 0.f, 1.f);
		const float wish_speed = move_speed * stamina_scale * stamina_scale;
		const float max_wishspeed = (std::min)(wish_speed, air_max_wishspeed);
		const float accel_term = air_accel * wish_speed * surface_friction * frame_time;
		const float speed = velocity.Length2d();
		const float velocity_angle = std::remainder(Math::Rad2Deg(std::atan2(velocity.y, velocity.x)), 360.f);
		const float velocity_delta = std::remainder(yaw - velocity_angle, 360.f);
		float wish_yaw = yaw;

		if (speed > 0.1f) {
			const float cos_angle = (max_wishspeed - accel_term) / speed;
			if (cos_angle < 1.f) {
				const float ideal_angle = Math::Rad2Deg(std::acos((std::max)(cos_angle, 0.f)));
				if (std::abs(velocity_delta) < 0.1f)
					wish_yaw = velocity_angle + (side_switch ? ideal_angle : -ideal_angle);
				else
					wish_yaw = velocity_angle + (velocity_delta > 0.f ? ideal_angle : -ideal_angle);
			}
		}

		const float wish_radians = Math::Deg2Rad(wish_yaw);
		Vector wish_dir(std::cos(wish_radians), std::sin(wish_radians), 0.f);
		const float wish_length = wish_dir.Length2d();

		if (wish_length >= 0.001f) {
			wish_dir /= wish_length;
			const float add_speed = max_wishspeed - velocity.Dot(wish_dir);
			if (add_speed > 0.f)
				velocity += wish_dir * (std::min)(accel_term, add_speed);
		}

		const float move_yaw = quantize ? std::remainder(cmd.cmd.base().viewangles().y(), 360.f) : wish_yaw;
		const float yaw_delta = quantize ? std::remainder(wish_yaw - move_yaw, 360.f) : 0.f;
		const float rotation = Math::Deg2Rad(cmd.cmd.base().viewangles().y() - std::remainder(move_yaw, 360.f));
		float forward = std::clamp(std::cos(rotation), -1.f, 1.f);
		float left = std::clamp(-std::sin(rotation), -1.f, 1.f);

		if (std::fabsf(forward) < 0.001f)
			forward = 0.f;

		if (std::fabsf(left) < 0.001f)
			left = 0.f;

		auto subtick = bhop::add(cmd, when);
		if (!subtick)
			break;

		subtick->set_analog_forward_delta(forward - last_move.x);
		subtick->set_analog_left_delta(left - last_move.y);
		if (yaw_delta != last_yaw_delta)
			subtick->set_yaw_delta(yaw_delta - last_yaw_delta);

		last_move = { forward, left };
		last_yaw_delta = yaw_delta;
		velocity.z -= gravity * frame_time;
		surface_friction = velocity.z > 0.f && velocity.z <= 140.f ? 0.25f : 1.f;
		stamina = (std::max)(0.f, stamina - stamina_recovery * frame_time);
		side_switch = !side_switch;
	}

	if (!i)
		return;

	base->set_forwardmove(last_move.x);
	base->set_leftmove(last_move.y);

	set_button(cmd, IN_FORWARD, last_move.x > 0.f);
	set_button(cmd, IN_BACK, last_move.x < 0.f);
	set_button(cmd, IN_MOVELEFT, last_move.y > 0.f);
	set_button(cmd, IN_MOVERIGHT, last_move.y < 0.f);
    }
    void after(CUserCmd &cmd,const Input &in)
    {
	if ((in.flags & FL_ONGROUND) || !this->m_bShouldStuck) {
		this->m_bShouldStuck = false;
		return;
	}

	Vector velocity = in.abs_velocity;
	velocity.z = 0.f;

	float speed = velocity.Length2d();
	if (speed < 1.0f) {
		cmd.cmd.mutable_base()->set_forwardmove(0.f);
		cmd.cmd.mutable_base()->set_leftmove(0.f);

		const auto move_mask = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;
		cmd.button_states.buttonstate1 &= ~move_mask;
		cmd.button_states.buttonstate2 &= ~move_mask;
		cmd.button_states.buttonstate3 &= ~move_mask;

		this->m_bShouldStuck = false;
		return;
	}

	Vector wish_dir = Vector(-velocity.x / speed, -velocity.y / speed, 0.f);

	float ideal = ((std::max)(in.weapon_max_speed[0], 10.0f)) * (in.air_accel * in.surface_friction * (1.f / 64));

	float ratio = 1.0f;
	if (speed < ideal && ideal > 0.0f)
		ratio = std::clamp(speed / ideal, 0.0f, 1.0f);

	float yaw = Math::Deg2Rad(cmd.cmd.mutable_base()->viewangles().y());
	Vector forward = Vector(std::cosf(yaw), std::sinf(yaw), 0.f);
	Vector left = Vector(std::sinf(yaw), -std::cosf(yaw), 0.f);

	float fmove = wish_dir.Dot(forward) * ratio;
	float lmove = wish_dir.Dot(left) * ratio;

	cmd.cmd.mutable_base()->set_forwardmove(fmove);
	cmd.cmd.mutable_base()->set_leftmove(-lmove);

	const auto move_mask = IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT;
	cmd.button_states.buttonstate1 &= ~move_mask;
	cmd.button_states.buttonstate2 &= ~move_mask;
	cmd.button_states.buttonstate3 &= ~move_mask;

	if (fmove > 0.01f)
		cmd.button_states.buttonstate1 |= IN_FORWARD;
	else if (fmove < -0.01f)
		cmd.button_states.buttonstate1 |= IN_BACK;

	if (-lmove > 0.01f)
		cmd.button_states.buttonstate1 |= IN_MOVELEFT;
	else if (-lmove < -0.01f)
		cmd.button_states.buttonstate1 |= IN_MOVERIGHT;

	this->m_bShouldStuck = false;
    }
};
} // namespace movement::advanced_strafe


namespace movement::advanced_strafe
{
namespace
{
using TrickCore::Field;
// EConVarType
constexpr std::uint32_t type_bool=0,type_float32=7;

Controller advanced_autostrafe;
void *actor{};

struct Pre
{
    Vector velocity,abs_velocity;
    unsigned flags{};
};

struct Planned
{
    bool valid{};
    std::uint32_t command{};
    Output out;
    std::uint64_t buttons[3]{};
};
Planned planned;

template<class T> bool read(const void *owner,const char *type,const char *name,T &out)
{
    const auto offset=Field(type,name);
    return owner && offset && shared::copy(static_cast<const char *>(owner)+offset,&out,sizeof(out));
}

// CCSGOInput current_move_data.viewangles (+0x68c = its y). Proven on the installed client (timestamp 6b04b843):
// GetViewAngles (0xb6ba40) with no subtick entries returns `lea rax,[rcx+688h]` at +0x36
std::uint32_t move_data_angles()
{
    static const std::uint32_t offset=[]
    {
        const std::uint8_t *fn=Utils::Memory::SignatureScan("client.dll","4C 8B C1 85 D2 74 ? 48 8D 05");
        std::uint8_t code[8]{};
        std::uint32_t found=0;
        if(fn && shared::copy(fn+0x36,code,sizeof(code)) && code[0]==0x48 && code[1]==0x8d && code[2]==0x81 && code[7]==0xc3)
            std::memcpy(&found,code+3,4);
        if(found!=0x688)
        {
            MESSAGE_INFO("[strafe] advanced: CCSGOInput move data angles not proven (GetViewAngles %p, +0x%X != 0x688), advanced strafe yields",fn,found);
            return 0u;
        }
        return found;
    }();
    return offset;
}

bool read_pre(void *pawn,Pre &pre)
{
    const auto net=Field("C_BaseEntity","m_vecVelocity");
    float abs[3]{};
    if(!net || !read(pawn,"C_BaseEntity","m_fFlags",pre.flags) || !read(pawn,"C_BaseEntity","m_vecAbsVelocity",abs))return false;
    // CNetworkVelocityVector: 16-byte prefix, 8-byte components
    float networked[3]{};
    for(unsigned i=0;i<3;++i)
        if(!shared::copy(static_cast<char *>(pawn)+net+0x10+8*i,networked+i,4) || !std::isfinite(networked[i]) || !std::isfinite(abs[i]))return false;
    pre.velocity={networked[0],networked[1],networked[2]};
    pre.abs_velocity={abs[0],abs[1],abs[2]};
    return true;
}

// weapon data + direct movement service reads
bool collect(void *pawn,void *movement,bool jumping,Input &out,const Pre &pre)
{
    void *services{};std::uint32_t handle{};
    if(!read(pawn,"C_BasePlayerPawn","m_pWeaponServices",services) || !services ||
       !read(services,"CPlayer_WeaponServices","m_hActiveWeapon",handle))return false;
    const C_BaseHandle weapon_handle(handle);
    auto *weapon=weapon_handle.IsValid()?EntitySystem::GetEntityByHandle(weapon_handle):nullptr;
    if(!weapon)return false;
    const auto subclass=Field("C_BaseEntity","m_nSubclassID");
    void *data{};
    if(!subclass || !shared::copy(reinterpret_cast<char *>(weapon)+subclass+8,&data,sizeof(data)) || !data)return false;
    float maxspeed{},scale{},forward{},left{},friction{},stamina{};
    std::array<float,2> speeds{};int mode{};unsigned flags{};
    std::uint64_t buttons[4]{}; // CInButtonState: vtable, buttonstate1 / 2 / 3
    if(!read(movement,"CPlayer_MovementServices","m_flMaxspeed",maxspeed) || !read(data,"CCSWeaponBaseVData","m_flMaxSpeed",speeds) ||
       !read(weapon,"C_CSWeaponBase","m_weaponMode",mode) || !read(pawn,"C_BaseEntity","m_flActualGravityScale",scale) ||
       !read(movement,"CPlayer_MovementServices","m_nButtons",buttons) ||
       !read(movement,"CPlayer_MovementServices","m_flCmdForwardMove",forward) ||
       !read(movement,"CPlayer_MovementServices","m_flCmdLeftMove",left) ||
       !read(movement,"CPlayer_MovementServices_Humanoid","m_flSurfaceFriction",friction) ||
       !read(movement,"CCSPlayer_MovementServices","m_flStamina",stamina) || !read(pawn,"C_BaseEntity","m_fFlags",flags))return false;
    auto *input=Interfaces::pCSGOInput;
    const auto angles=move_data_angles();
    if(!input || !angles || !shared::copy(reinterpret_cast<char *>(input)+angles+4,&out.yaw,sizeof(out.yaw)))return false;
    out.velocity=pre.velocity;
    out.abs_velocity=pre.abs_velocity;
    out.flags=pre.flags;
    out.previous_buttons=buttons[1];
    out.previous_forward=forward;out.previous_left=left;
    out.max_speed=maxspeed;
    out.weapon_max_speed[0]=speeds[0];out.weapon_max_speed[1]=speeds[1];
    out.weapon_mode=mode;out.gravity_scale=scale;
    out.surface_friction=friction;out.stamina=stamina;out.jumping=jumping;
    auto *cvars=Interfaces::pConVar;
    if(!cvars)return false;
    static const char *names[]={"sv_airaccelerate","sv_air_max_wishspeed","sv_maxspeed",
        "sv_gravity","sv_staminarecoveryrate","sv_quantize_movement_input","sv_enablebunnyhopping"};
    static CConVar *vars[7]{};
    for(unsigned i=0;i<7;++i) if(!vars[i]) vars[i]=cvars->GetConVar(names[i]);
    float *floats[]={&out.air_accel,&out.air_max_wishspeed,&out.sv_maxspeed,&out.gravity,&out.stamina_recovery};
    for(unsigned i=0;i<5;++i)
    {
        if(!vars[i] || vars[i]->nType!=type_float32 || !std::isfinite(vars[i]->value.fl))return false;
        *floats[i]=vars[i]->value.fl;
    }
    if(!vars[5] || vars[5]->nType!=type_bool || !vars[6] || vars[6]->nType!=type_bool)return false;
    out.quantize=vars[5]->value.i1;out.enable_bunnyhopping=vars[6]->value.i1;
    for(float value : {out.yaw,maxspeed,speeds[0],speeds[1],scale,forward,left,friction,stamina,
                       out.velocity.x,out.velocity.y,out.velocity.z,out.abs_velocity.x,out.abs_velocity.y,out.abs_velocity.z})
        if(!std::isfinite(value))return false;
    return true;
}

// the original subticks go: the game's move keys, analog and view-only steps;
// the button steps the features wrote before (bhop / jumpbug / long jump ...) stay
void prepare(::CUserCmd *pCommand)
{
    RemoveMovementSteps(pCommand,MOVE_KEYS,true);
    RemoveAngleOnlySteps(pCommand);
}

bool wrote(const Output &out)
{
    return out.count || out.move_set;
}

void apply(::CUserCmd *pCommand,const Output &out,const std::uint64_t buttons[3])
{
    prepare(pCommand);
    for(int i=0;i<out.count;++i)
    {
        const Step &s=out.steps[i];
        CSubtickMoveStep *step=AddStep(pCommand,0,false,s.when,s.forward,s.left,false,true,false);
        if(step && s.has_yaw)
        {
            step->SetBits(MOVESTEP_BITS_ANALOG_YAW_DELTA);
            step->AnalogYawDelta=s.yaw;
        }
    }
    if(out.move_set)SetBaseMove(pCommand,out.forward,out.left);
    WriteButtonStates(pCommand,MOVE_KEYS,buttons[0],buttons[1],buttons[2]);
    SortSubtickSteps(pCommand);
}

void yield(const char *why)
{
    static ULONGLONG last=0;
    if(LogEvery(last,2000))MESSAGE_INFO("[strafe] advanced: %s",why);
}
}

void plan(::CUserCmd *pCommand)
{
    planned.valid=false;
    C_CSPlayerPawn *pawn=Globals::LocalPlayerPawn;
    CCSPlayerController *controller=Globals::LocalPlayerController;
    const bool active=GET_VARIABLE(g_variables.m_mv_air_strafe,bool) && BindActive(g_variables.m_mv_air_strafe_key);
    if(pawn!=actor || !active || MoveTypeNow()!=MovementInternal::MOVETYPE_WALK)advanced_autostrafe.reset();
    actor=pawn;
    // strafe active and jumpbug does not own the input
    if(!active || JumpBugActive || !pawn || !controller || MoveTypeNow()!=MovementInternal::MOVETYPE_WALK)return;
    if(!RunCommandTrial::Ready() || RunCommandTrial::Running()){yield("native prediction unavailable");return;}
    void *movement{};
    if(!read(pawn,"C_BasePlayerPawn","m_pMovementServices",movement) || !movement)return;

    const std::uint32_t number=pCommand->CommandNumber;
    // jumping = a jump press of ours in this cmd
    const bool jumping=JumpPressCommand==number;
    Pre before_state;Input advanced_input;bool ready=false;
    if(!RunCommandTrial::CommandStart(controller,pawn,pCommand,[&]{ready=read_pre(pawn,before_state) && collect(pawn,movement,jumping,advanced_input,before_state);}))
    {yield("no command start");return;}
    if(!ready){yield("collect failed (weapon VData / services / cvars / move data yaw)");return;}
    std::vector<::CUserCmd *> before;
    const bool predicted=RunCommandTrial::Unpredicted(controller,pawn,pCommand,before);

    shared::CommandBackup backup(*pCommand);
    if(backup.count<0){yield("command unreadable");return;}
    prepare(pCommand);
    Output out;
    out.base_steps=SubtickStepCount(pCommand);
    Cmd command;
    command.button_states.buttonstate1=pCommand->ButtonState.Value;
    command.button_states.buttonstate2=pCommand->ButtonState.ValueChanged;
    command.button_states.buttonstate3=pCommand->ButtonState.ValueScroll;
    const CBaseUserCmdPB *base=pCommand->CSGOUserCmd.BaseUserCmd;
    command.cmd.b.out=&out;
    command.cmd.b.angles.yaw_=base->ViewAngles?base->ViewAngles->Angle.y:0.f;

    advanced_autostrafe.run(command,advanced_input);
    const int steps=out.count;

    // the cmd as written through the game's movement, then AirStuck against the services it leaves
    bool after_ran=false;
    if(predicted)
    {
        std::uint64_t buttons[3]={command.button_states.buttonstate1,command.button_states.buttonstate2,command.button_states.buttonstate3};
        apply(pCommand,out,buttons);
        Input after_input;bool after_ready=false;
        const int ticks=RunCommandTrial::Run(controller,pawn,pCommand,before,1,[&](int)->bool
        {
            after_ready=collect(pawn,movement,jumping,after_input,before_state);
            return true;
        });
        if(ticks>0 && after_ready)
        {
            advanced_autostrafe.after(command,after_input);
            after_ran=true;
        }
    }
    if(!backup.restore()){yield("command restore failed");return;}
    if(!predicted)yield("unpredicted commands unreadable, AirStuck skipped");

    planned.valid=wrote(out);
    planned.command=number;
    planned.out=out;
    planned.buttons[0]=command.button_states.buttonstate1;
    planned.buttons[1]=command.button_states.buttonstate2;
    planned.buttons[2]=command.button_states.buttonstate3;

    static ULONGLONG last=0;
    if(planned.valid && LogEvery(last,1000))
        MESSAGE_INFO("[strafe] advanced: cmd %u, %d steps (%d kept), move %.2f/%.2f, quantize %d, %s%s",number,steps,out.base_steps,out.forward,out.left,
            advanced_input.quantize?1:0,after_ran?"after ran":"after skipped",(command.button_states.buttonstate1&IN_SPEED)?", air stuck":"");
}

bool emit(::CUserCmd *pCommand)
{
    if(!planned.valid || planned.command!=pCommand->CommandNumber)return false;
    apply(pCommand,planned.out,planned.buttons);
    MoveRebuiltCommand=pCommand->CommandNumber;
    return true;
}

void reset()
{
    advanced_autostrafe.reset();
    planned.valid=false;
}
}

namespace AdvancedStrafe
{
void Plan(CUserCmd* pCommand)
{
    movement::advanced_strafe::plan(pCommand);
}

bool Emit(CUserCmd* pCommand)
{
    return movement::advanced_strafe::emit(pCommand);
}

void Reset()
{
    movement::advanced_strafe::reset();
}
}
