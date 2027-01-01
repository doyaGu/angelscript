#ifndef JIT_CALL_H
#define JIT_CALL_H

#include <angelscript.h>
#include <vector>

BEGIN_AS_NAMESPACE

class asCScriptEngine;
class asCScriptFunction;

// A call of a registered function that the generated code makes directly, instead of
// through the engine. Both backends lower this shared semantic description.
struct SJITSystemCall
{
	enum { OBJ_NONE, OBJ_FIRST, OBJ_LAST };
	enum
	{
		VALUE_VOID, VALUE_I32, VALUE_I64, VALUE_F32, VALUE_F64, VALUE_PTR, VALUE_HANDLE,
		VALUE_OBJ1, VALUE_OBJ2, VALUE_OBJ4, VALUE_OBJ8, VALUE_OBJF4, VALUE_OBJF8,
		VALUE_OBJI2, VALUE_OBJF2, VALUE_OBJX1, VALUE_OBJX2, VALUE_OBJX3, VALUE_OBJX4,
		VALUE_OBJF32X2, VALUE_OBJF32X3, VALUE_OBJF32X4,
		VALUE_OBJF64X2, VALUE_OBJF64X3, VALUE_OBJF64X4,
		VALUE_BOOL,
		VALUE_I8, VALUE_U8, VALUE_I16, VALUE_U16 // only for the arguments
	};

	asCScriptFunction *function;  // registration described by this plan
	bool             nativeThis;  // a native method calling convention
	bool             returnFuncdef;
	bool             cleanupValues;
	int              cleanupCount;
	int              integerArgs; // native integer argument slots, including implicit ones
	int              retPartSize; // bytes per returned register
	int              obj;         // where the script object is passed as an argument
	bool             thisFromStack; // it is instead the native this pointer
	bool             auxiliaryThis; // auxiliary is the native this pointer
	bool             virtualThis; // resolve the function from the native this pointer
	bool             adjustThis;  // adjust the native this pointer for composition or inheritance
	bool             stdCall;     // use the callee-cleaned 32bit x86 calling convention
	bool             retOnStack;  // the value is returned to the location on the stack
	bool             retInMemory; // through the hidden pointer, which is passed first,
	bool             retAfterThis; // or after the native this pointer
	bool             returnAutoHandle; // add a reference to a returned handle
	bool             cleanArgs;   // clean value objects and handles passed through @+
	int              ret;         // the kind of the value returned, VALUE_VOID for retInMemory
	int              retParts;    // or of the members of the struct returned, if not 0,
	int              retBytes;    // whose first bytes are the object
	struct SArgument
	{
		int kind;       // VALUE_*, including the C++ representation of aggregates
		int bytes;      // exact bytes of an inline value object, zero otherwise
		int stackOffset;// dwords from the script stack pointer, including implicit args
		int partSize;   // HFA member size, zero for ordinary aggregates
		bool floating;
		bool autoHandle;
		int release;    // release behaviour for an auto handle, zero otherwise
	};
	std::vector<SArgument> args;
	int              popSize;     // dwords popped off the stack
};

// Describes registration semantics without choosing a backend. Backends apply
// their own ABI capability checks, then consume the completed plan read-only.
bool JIT_DescribeSystemCall(asCScriptEngine *engine, int funcId, SJITSystemCall &call);

END_AS_NAMESPACE
#endif
