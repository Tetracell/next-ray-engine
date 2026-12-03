#pragma once

class IPhysicsShellHolder;

// Live shell holders, so a stale back-reference (a geom whose owner was destroyed) can be told apart from a
// real one. A range check is not enough: a freed holder's storage gets recycled and the pointer looks fine.
namespace physics_holders
{
	void add(const IPhysicsShellHolder* p);
	void remove(const IPhysicsShellHolder* p);
	bool alive(const IPhysicsShellHolder* p);
}
