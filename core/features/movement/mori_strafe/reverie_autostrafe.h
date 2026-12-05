#pragma once
// Mori CMovement/reverie_autostrafe.h verbatim; host (bunnyhop.h / command / CUserCmd) = host.h
#include "host.h"
#include <cmath>
namespace mori::movement::advanced_strafe
{
// Reverie AirStrafer / AirStuck. Advanced supplies its live movement inputs and full native prediction lifecycle.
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
    bool quantize{}, enable_bunnyhopping{}, jumping{}, boost_takeoff{};
};
class Controller
{
    std::uint64_t last_buttons{},last_pressed{};
    bool side_switch{},m_bShouldStuck{};
    static float fraction(int i,int count) { return float(i)/float(count); }
    static void set_button(CUserCmd &cmd,std::uint64_t button,bool pressed)
    {
        auto &b=cmd.button_states;
        const auto changed=(b.buttonstate1^(pressed?button:0))&button;
        b.buttonstate3|=b.buttonstate2&changed;
        b.buttonstate2^=changed;b.buttonstate1^=changed;
    }
    static void sync(CUserCmd &cmd)
    {
        auto *b=cmd.cmd.mutable_base()->mutable_buttons_pb();
        b->set_buttonstate1(cmd.button_states.buttonstate1);
        b->set_buttonstate2(cmd.button_states.buttonstate2);
        b->set_buttonstate3(cmd.button_states.buttonstate3);
        command::movement_edited=true;
    }
public:
    void reset() { *this={}; }
    void run(CUserCmd &cmd,const Input &in,AppendStep append=nullptr)
    {
        if ((in.flags&FL_ONGROUND)&&!in.jumping&&!in.boost_takeoff) return;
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
		const float when = bhop::fraction(i, ticks, in.boost_takeoff);
		const float next_when = bhop::fraction(i + 1, ticks, in.boost_takeoff);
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

		auto subtick = bhop::add(cmd, when, append);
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
        sync(cmd);
    }
    void after(CUserCmd &cmd,const Input &in)
    {
	if ((in.flags & FL_ONGROUND) || !this->m_bShouldStuck) {
		this->m_bShouldStuck = false;
        sync(cmd);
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
        sync(cmd);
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
        sync(cmd);
    }
};
} // namespace mori::movement::advanced_strafe

