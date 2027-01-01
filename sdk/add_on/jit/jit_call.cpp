#include "jit_call.h"
#include "jit_runtime.h"
#include "as_scriptengine.h"
#include "as_scriptfunction.h"
#include "as_callfunc.h"
#include "as_objecttype.h"

BEGIN_AS_NAMESPACE

static int InlineValueArgKind(int size, bool floating, int hfaPartSize)
{
#ifdef AS_X86
	if( size >= 1 && size <= 16 )
		return SJITSystemCall::VALUE_OBJX1 + (size - 1) / 4;
#elif defined(AS_ARM64)
	if( hfaPartSize )
	{
		int parts = size / hfaPartSize;
		if( parts == 1 )
			return hfaPartSize == 4 ? SJITSystemCall::VALUE_OBJF4 : SJITSystemCall::VALUE_OBJF8;
		return (hfaPartSize == 4 ? SJITSystemCall::VALUE_OBJF32X2 : SJITSystemCall::VALUE_OBJF64X2) + parts - 2;
	}
	if( !floating && size >= 1 && size <= 16 )
		return SJITSystemCall::VALUE_OBJX1 + (size - 1) / 4;
#endif
	if( floating )
		return size > 8 ? SJITSystemCall::VALUE_OBJF2 :
		       size == 4 ? SJITSystemCall::VALUE_OBJF4 : SJITSystemCall::VALUE_OBJF8;
	if( size > 8 )
		return SJITSystemCall::VALUE_OBJI2;
	switch( size )
	{
	case 1: return SJITSystemCall::VALUE_OBJ1;
	case 2: return SJITSystemCall::VALUE_OBJ2;
	case 4: return SJITSystemCall::VALUE_OBJ4;
	case 8: return SJITSystemCall::VALUE_OBJ8;
	default: return SJITSystemCall::VALUE_VOID;
	}
}

bool JIT_DescribeSystemCall(asCScriptEngine *engine, int funcId, SJITSystemCall &call)
{
	if( funcId < 0 || asUINT(funcId) >= engine->scriptFunctions.GetLength() )
		return false;
	asCScriptFunction *descr = engine->scriptFunctions[funcId];
	if( descr == 0 || descr->funcType != asFUNC_SYSTEM || descr->sysFuncIntf == 0 )
		return false;
	call = SJITSystemCall();
	call.function = descr;
	asSSystemFunctionInterface *sysFunc = descr->sysFuncIntf;

	call.obj = SJITSystemCall::OBJ_NONE;
	call.thisFromStack = false;
	call.auxiliaryThis = false;
	call.virtualThis = false;
	call.adjustThis = false;
	call.stdCall = false;
	switch( sysFunc->callConv )
	{
	case ICC_CDECL:
		break;
	case ICC_STDCALL:
		call.stdCall = true;
		break;
	case ICC_THISCALL:
		if( sysFunc->auxiliary )
			call.auxiliaryThis = true;
		else
			call.thisFromStack = true;
		break;
#ifdef GNU_STYLE_VIRTUAL_METHOD
	case ICC_VIRTUAL_THISCALL:
		call.thisFromStack = true;
		call.virtualThis = true;
		break;
#endif
	case ICC_THISCALL_OBJFIRST:
		if( !sysFunc->auxiliary )
			return false;
		call.auxiliaryThis = true;
		call.obj = SJITSystemCall::OBJ_FIRST;
		break;
	case ICC_THISCALL_OBJLAST:
		if( !sysFunc->auxiliary )
			return false;
		call.auxiliaryThis = true;
		call.obj = SJITSystemCall::OBJ_LAST;
		break;
#ifdef GNU_STYLE_VIRTUAL_METHOD
	case ICC_VIRTUAL_THISCALL_OBJFIRST:
		if( !sysFunc->auxiliary )
			return false;
		call.auxiliaryThis = true;
		call.virtualThis = true;
		call.obj = SJITSystemCall::OBJ_FIRST;
		break;
	case ICC_VIRTUAL_THISCALL_OBJLAST:
		if( !sysFunc->auxiliary )
			return false;
		call.auxiliaryThis = true;
		call.virtualThis = true;
		call.obj = SJITSystemCall::OBJ_LAST;
		break;
#endif
	case ICC_CDECL_OBJFIRST:
		call.obj = SJITSystemCall::OBJ_FIRST;
		break;
	case ICC_CDECL_OBJLAST:
		call.obj = SJITSystemCall::OBJ_LAST;
		break;
	default:
		return false;
	}

	call.nativeThis = call.thisFromStack || call.auxiliaryThis;
	call.adjustThis = sysFunc->compositeOffset || sysFunc->isCompositeIndirect || sysFunc->baseOffset;
	if( call.adjustThis && !call.thisFromStack )
		return false;
	if( sysFunc->auxiliary && !call.auxiliaryThis )
		return false;
	int cleanupCount = JIT_GetSystemCallCleanupCount(descr, true);
	if( cleanupCount < 0 )
		return false;
	call.cleanupCount = cleanupCount;
	call.cleanupValues = sysFunc->takesObjByVal;
	call.cleanArgs = cleanupCount != 0;

	// The value returned. A value type returned by value is stored where the caller
	// pushed the location, by the function itself through the hidden pointer or from
	// the registers it is returned in
	const asCDataType &rt = descr->returnType;
	call.retOnStack  = descr->DoesReturnOnStack();
	call.retInMemory = call.retOnStack && sysFunc->hostReturnInMemory;
	call.retAfterThis = false;
	call.returnAutoHandle = sysFunc->returnAutoHandle;
	call.retParts    = 0;
	call.retBytes    = call.retOnStack ? rt.GetSizeInMemoryBytes() : 0;
	call.retPartSize = 8;
	call.returnFuncdef = rt.IsFuncdef();
	int retSize;
#if defined(AS_X64_GCC) || defined(AS_ARM64)
	const int objSize = call.retOnStack ? rt.GetSizeInMemoryBytes() : 0;
#endif
#ifdef AS_ARM64
	// The aggregates of up to four floats or doubles in a floating point register
	// each, like CJITCodeGen::EmitDirectSystemCall calls them
	const asQWORD retFlags = call.retOnStack ? rt.GetTypeInfo()->flags : 0;
	if( (retFlags & asOBJ_APP_CLASS_ALLFLOATS) && !(retFlags & COMPLEX_MASK) &&
		objSize <= 4 * ((retFlags & asOBJ_APP_CLASS_ALIGN8) ? 8 : 4) )
	{
		int partSize = (retFlags & asOBJ_APP_CLASS_ALIGN8) ? 8 : 4;
		if( objSize % partSize )
			return false;
		call.retInMemory = false;
		call.ret = partSize == 4 ? SJITSystemCall::VALUE_F32 : SJITSystemCall::VALUE_F64;
		call.retPartSize = partSize;
		call.retParts = objSize / partSize;
		call.retBytes = objSize;
		retSize = sysFunc->hostReturnSize;
	}
	else
#endif
#if defined(AS_X64_GCC) || defined(AS_ARM64)
	// The other objects of 9 to 16 bytes that aren't returned in memory, in two
	// registers for integers, or two for floats if the engine says they hold floats
	if( call.retOnStack && !call.retInMemory && (sysFunc->hostReturnSize == 3 || sysFunc->hostReturnSize == 4) )
	{
		call.ret = sysFunc->hostReturnFloat ? SJITSystemCall::VALUE_F64 : SJITSystemCall::VALUE_I64;
		call.retParts = 2;
		call.retBytes = objSize;
		retSize = sysFunc->hostReturnSize;
	}
	else
#endif
	if( call.retInMemory )
	{
#if defined(_MSC_VER) && (defined(AS_X86) || defined(AS_X64_MSVC))
		call.retAfterThis = call.thisFromStack || call.auxiliaryThis;
#endif
		call.ret = SJITSystemCall::VALUE_VOID;
		retSize = AS_PTR_SIZE;
	}
	else if( call.retOnStack )
	{
		if( sysFunc->hostReturnSize == 1 )
			call.ret = sysFunc->hostReturnFloat ? SJITSystemCall::VALUE_F32 : SJITSystemCall::VALUE_I32;
		else if( sysFunc->hostReturnSize == 2 )
			call.ret = sysFunc->hostReturnFloat ? SJITSystemCall::VALUE_F64 : SJITSystemCall::VALUE_I64;
		else
			return false;
		retSize = sysFunc->hostReturnSize;
	}
	else if( rt.GetTokenType() == ttVoid && !rt.IsReference() ) { call.ret = SJITSystemCall::VALUE_VOID;   retSize = 0; }
	else if( rt.IsReference() )                                 { call.ret = SJITSystemCall::VALUE_PTR;    retSize = AS_PTR_SIZE; }
	else if( rt.IsObjectHandle() )                              { call.ret = SJITSystemCall::VALUE_HANDLE; retSize = AS_PTR_SIZE; }
	else if( rt.IsObject() || rt.IsFuncdef() )                  return false;
	else if( rt.IsFloatType() )                                 { call.ret = SJITSystemCall::VALUE_F32;    retSize = 1; }
	else if( rt.IsDoubleType() )                                { call.ret = SJITSystemCall::VALUE_F64;    retSize = 2; }
	else if( rt.IsBooleanType() )                               { call.ret = SJITSystemCall::VALUE_BOOL;   retSize = 1; }
	else if( rt.GetSizeOnStackDWords() == 2 )                   { call.ret = SJITSystemCall::VALUE_I64;    retSize = 2; }
	else                                                        { call.ret = SJITSystemCall::VALUE_I32;    retSize = 1; }
	if( call.returnAutoHandle && call.ret != SJITSystemCall::VALUE_HANDLE )
		return false;
	bool retFloat = call.ret == SJITSystemCall::VALUE_F32 || call.ret == SJITSystemCall::VALUE_F64;
	if( sysFunc->hostReturnSize != retSize || (!call.retParts && sysFunc->hostReturnFloat != retFloat) )
		return false;

	// Expand variable-type parameters once, retaining exact sizes and ownership
	// actions for both machine-code lowering and C++ emission.
	int implicit = (call.obj != SJITSystemCall::OBJ_NONE || call.thisFromStack ? AS_PTR_SIZE : 0) +
		(call.retOnStack ? AS_PTR_SIZE : 0);
	int size = 0, intArgs = 0;
	asUINT clean = 0;
	for( asUINT n = 0; n < descr->parameterTypes.GetLength(); n++ )
	{
		const asCDataType &pt = descr->parameterTypes[n];
		SJITSystemCall::SArgument arg = {};
		arg.stackOffset = implicit + size;
		arg.autoHandle = !call.cleanupValues && n < sysFunc->paramAutoHandles.GetLength() && sysFunc->paramAutoHandles[n];
		if( pt.GetTokenType() == ttQuestion )
		{
			if( arg.autoHandle ) return false;
			arg.kind = SJITSystemCall::VALUE_PTR;
			call.args.push_back(arg);
			arg.kind = SJITSystemCall::VALUE_I32;
			arg.stackOffset += AS_PTR_SIZE;
			call.args.push_back(arg);
			size += AS_PTR_SIZE + 1;
			intArgs += 2;
			continue;
		}
		if( pt.IsReference() || pt.IsObjectHandle() || pt.IsFuncdef() )
		{
			arg.kind = SJITSystemCall::VALUE_PTR;
			size += AS_PTR_SIZE;
			intArgs++;
		}
		else if( pt.IsObject() )
		{
			int valueSize = JIT_GetInlineValueArgSize(descr, n, &arg.floating, &arg.partSize);
			arg.bytes = valueSize > 0 ? valueSize : 0;
			arg.kind = arg.bytes ? InlineValueArgKind(arg.bytes, arg.floating, arg.partSize) : SJITSystemCall::VALUE_PTR;
			if( arg.kind == SJITSystemCall::VALUE_VOID ) return false;
			size += AS_PTR_SIZE;
			if( !arg.floating ) intArgs += arg.bytes > 8 ? 2 : 1;
		}
		else if( pt.IsFloatType() ) { arg.kind = SJITSystemCall::VALUE_F32; size++; }
		else if( pt.IsDoubleType() ) { arg.kind = SJITSystemCall::VALUE_F64; size += 2; }
		else if( pt.IsBooleanType() ) { arg.kind = SJITSystemCall::VALUE_BOOL; size++; intArgs++; }
		else if( pt.GetSizeOnStackDWords() == 2 ) { arg.kind = SJITSystemCall::VALUE_I64; size += 2; intArgs++; }
		else
		{
			// The caller extends the narrow integers on some platforms, which takes their type
			int bytes = pt.GetSizeInMemoryBytes();
			if( bytes == 1 )      arg.kind = pt.IsUnsignedType() ? SJITSystemCall::VALUE_U8 : SJITSystemCall::VALUE_I8;
			else if( bytes == 2 ) arg.kind = pt.IsUnsignedType() ? SJITSystemCall::VALUE_U16 : SJITSystemCall::VALUE_I16;
			else                  arg.kind = SJITSystemCall::VALUE_I32;
			size++;
			intArgs++;
		}
		if( arg.autoHandle )
		{
			if( arg.kind != SJITSystemCall::VALUE_PTR || clean >= asUINT(cleanupCount) ) return false;
			arg.release = sysFunc->cleanArgs[clean++].ot->beh.release;
		}
		call.args.push_back(arg);
	}
	if( size != sysFunc->paramSize || (!call.cleanupValues && clean != asUINT(cleanupCount)) ) return false;
	call.integerArgs = intArgs + (call.obj != SJITSystemCall::OBJ_NONE ? 1 : 0) +
		(call.nativeThis ? 1 : 0) + (call.retInMemory ? 1 : 0);
	call.popSize = implicit + size;
	return true;
}

END_AS_NAMESPACE
