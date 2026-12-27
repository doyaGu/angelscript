/*
   AngelCode Scripting Library
   Copyright (c) 2003-2013 Andreas Jonsson

   This software is provided 'as-is', without any express or implied 
   warranty. In no event will the authors be held liable for any 
   damages arising from the use of this software.

   Permission is granted to anyone to use this software for any 
   purpose, including commercial applications, and to alter it and 
   redistribute it freely, subject to the following restrictions:

   1. The origin of this software must not be misrepresented; you 
      must not claim that you wrote the original software. If you use
      this software in a product, an acknowledgment in the product 
      documentation would be appreciated but is not required.

   2. Altered source versions must be plainly marked as such, and 
      must not be misrepresented as being the original software.

   3. This notice may not be removed or altered from any source 
      distribution.

   The original version of this library can be located at:
   http://www.angelcode.com/angelscript/

   Andreas Jonsson
   andreas@angelcode.com
*/


//
// as_atomic.h
//
// The asCAtomic class provides methods for performing threadsafe
// operations on a single dword, e.g. reference counting and 
// bitfields.
//



#ifndef AS_ATOMIC_H
#define AS_ATOMIC_H

#include "as_config.h"
#if defined(_MSC_VER)
#include <intrin.h>
#endif

BEGIN_AS_NAMESPACE

// Suspend can be requested from another thread, including AS_NO_THREADS builds.
// Keep the public VM register layout unchanged and use atomic byte accesses in
// the interpreter and AOT code. Generated native code uses single-byte loads.
inline bool asAtomicLoad(const bool &value)
{
#if defined(__clang__) || (defined(__GNUC__) && (__GNUC__ * 100 + __GNUC_MINOR__ >= 407))
	return __atomic_load_n(&value, __ATOMIC_RELAXED);
#elif defined(_MSC_VER)
	return _InterlockedCompareExchange8((volatile char*)&value, 0, 0) != 0;
#elif defined(__GNUC__)
	return __sync_val_compare_and_swap(const_cast<bool*>(&value), false, false);
#else
	asAcquireExclusiveLock();
	bool result = value;
	asReleaseExclusiveLock();
	return result;
#endif
}

inline void asAtomicStore(bool &value, bool desired)
{
#if defined(__clang__) || (defined(__GNUC__) && (__GNUC__ * 100 + __GNUC_MINOR__ >= 407))
	__atomic_store_n(&value, desired, __ATOMIC_RELAXED);
#elif defined(_MSC_VER)
	_InterlockedExchange8((volatile char*)&value, desired ? 1 : 0);
#elif defined(__GNUC__)
	while( !__sync_bool_compare_and_swap(&value, !desired, desired) && asAtomicLoad(value) != desired ) {}
#else
	asAcquireExclusiveLock();
	value = desired;
	asReleaseExclusiveLock();
#endif
}

class asCAtomicBool
{
public:
	asCAtomicBool() : value(false) {}
	operator bool() const { return asAtomicLoad(value); }
	asCAtomicBool &operator=(bool desired) { asAtomicStore(value, desired); return *this; }
private:
	bool value;
	asCAtomicBool(const asCAtomicBool &);
	asCAtomicBool &operator=(const asCAtomicBool &);
};

inline asDWORD asAtomicLoad(const asDWORD &value)
{
#if defined(__clang__) || (defined(__GNUC__) && (__GNUC__ * 100 + __GNUC_MINOR__ >= 407))
	return __atomic_load_n(&value, __ATOMIC_RELAXED);
#elif defined(_MSC_VER)
	return asDWORD(_InterlockedCompareExchange((volatile long*)&value, 0, 0));
#elif defined(__GNUC__)
	return __sync_val_compare_and_swap(const_cast<asDWORD*>(&value), 0, 0);
#else
	asAcquireExclusiveLock();
	asDWORD result = value;
	asReleaseExclusiveLock();
	return result;
#endif
}

inline void asAtomicStore(asDWORD &value, asDWORD desired)
{
#if defined(__clang__) || (defined(__GNUC__) && (__GNUC__ * 100 + __GNUC_MINOR__ >= 407))
	__atomic_store_n(&value, desired, __ATOMIC_RELAXED);
#elif defined(_MSC_VER)
	_InterlockedExchange((volatile long*)&value, long(desired));
#elif defined(__GNUC__)
	asDWORD previous;
	do { previous = asAtomicLoad(value); } while( !__sync_bool_compare_and_swap(&value, previous, desired) );
#else
	asAcquireExclusiveLock();
	value = desired;
	asReleaseExclusiveLock();
#endif
}

class asCAtomic
{
public:
	asCAtomic();

	asDWORD get() const;
	void    set(asDWORD val);

	// Increase and return new value
	asDWORD atomicInc();

	// Decrease and return new value
	asDWORD atomicDec();

protected:
	asDWORD value;
};

END_AS_NAMESPACE

#endif
