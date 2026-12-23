#pragma once

// L2 `physics`: read-only view of one collision geometry of a physics element (was
// `xrEngine/IPhysicsGeometry.h`; moved down in M3.5 #37, the old path forwards here).

template <class T> struct _vector3;
using Fvector = _vector3<float>;
struct Fmatrix;

class IPhysicsGeometry
{
public:
    virtual void get_Box(Fmatrix& form, Fvector& sz) const = 0;
    virtual bool collide_fluids() const = 0;

protected:
    ~IPhysicsGeometry() = default;
};
