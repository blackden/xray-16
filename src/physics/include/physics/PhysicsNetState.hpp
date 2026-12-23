#pragma once

// L2 `physics` (M3.5 #37): network/save state of a physics body (PhysicsNetState) and the
// interface of objects that sync it. Moved down from `xrServerEntities/PHNetState.h` and
// `xrServerEntities/PHSynchronize.h` (those paths forward here for L4). The (de)serialization
// only needs L0 (`NET_Packet`, `IReader`) and lives in `physics/src/PhysicsNetState.cpp`.

#include "xrCore/_vector3d.h"
#include "xrCore/_quaternion.h"
#include "xrCommon/xr_vector.h"

class NET_Packet;
class IReader;
struct SPHNetState
{
    Fvector linear_vel;
    Fvector angular_vel;
    Fvector force;
    Fvector torque;
    Fvector position;
    Fvector previous_position;
    union
    {
        Fquaternion quaternion;
        struct
        {
            Fvector accel;
            float max_velocity;
        };
    };
    Fquaternion previous_quaternion;
    bool enabled;
    void net_Export(NET_Packet& P);
    void net_Import(NET_Packet& P);
    void net_Import(IReader& P);
    void net_Save(NET_Packet& P);
    void net_Load(NET_Packet& P);
    void net_Load(IReader& P);
    void net_Save(NET_Packet& P, const Fvector& min, const Fvector& max);
    void net_Load(NET_Packet& P, const Fvector& min, const Fvector& max);
    void net_Load(IReader& P, const Fvector& min, const Fvector& max);

private:
    template <typename src> void read(src& P);
    template <typename src> void read(src& P, const Fvector& min, const Fvector& max);
};

using PHNETSTATE_VECTOR = xr_vector<SPHNetState>;

struct SPHBonesData
{
    u64 bones_mask;
    u16 root_bone;
    PHNETSTATE_VECTOR bones;
    Fvector m_min;
    Fvector m_max;

    SPHBonesData();
    void net_Save(NET_Packet& P);
    void net_Load(NET_Packet& P);
    void net_Load(IReader& P);
    void set_min_max(const Fvector& _min, const Fvector& _max);
    const Fvector& get_min() const { return m_min; }
    const Fvector& get_max() const { return m_max; }
};

class CPHSynchronize
{
public:
    virtual ~CPHSynchronize() = default;
    virtual void net_Export(NET_Packet& /*P*/) {} // export to server
    virtual void net_Import(NET_Packet& /*P*/) {}
    virtual void get_State(SPHNetState& state) = 0;
    virtual void set_State(const SPHNetState& state) = 0;
    virtual void cv2obj_Xfrom(const Fquaternion& q, const Fvector& pos, Fmatrix& xform) = 0;
    virtual void cv2bone_Xfrom(const Fquaternion& q, const Fvector& pos, Fmatrix& xform) = 0;
};

namespace xray::physics
{
using PhysicsNetState = SPHNetState;
using PhysicsBonesNetState = SPHBonesData;
} // namespace xray::physics
