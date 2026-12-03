#include "stdafx.h"

#include "PHSoundPlayer.h"
#include "PhysicsShellHolder.h"
#include "physics_holders.h"

CPHSoundPlayer::CPHSoundPlayer(CPhysicsShellHolder* obj)
{
	m_object = obj;
}

CPHSoundPlayer::~CPHSoundPlayer()
{
	m_sound.stop();
	m_object = NULL;
}

void CPHSoundPlayer::Play(SGameMtlPair* mtl_pair, const Fvector& pos)
{
	// A contact callback can reach a sound player whose owner is already gone (freed, storage recycled); the
	// virtual call below would then read through a garbage pointer.
	if (!physics_holders::alive(m_object))
	{
		Msg("! [physics] sound player for a dead object: m_object %p", (void*)m_object);
		m_object = nullptr;
		return;
	}
	if (!m_sound._feedback())
	{
		Fvector vel;
		m_object->PHGetLinearVell(vel);
		if (vel.square_magnitude() > 0.01f)
		{
#ifdef DEBUG
			CLONE_MTL_SOUND_CHECK(m_sound, mtl_pair, CollideSounds);
#endif
			CLONE_MTL_SOUND_DO(m_sound, mtl_pair, CollideSounds);
			m_sound.play_at_pos(smart_cast<CPhysicsShellHolder*>(m_object), pos);
		}
	}
}
