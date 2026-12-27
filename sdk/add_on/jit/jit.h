#ifndef JIT_H
#define JIT_H

#ifndef ANGELSCRIPT_H
// Avoid having to inform include path if header is already include before
#include <angelscript.h>
#endif

#include <stdio.h>
#include <vector>

BEGIN_AS_NAMESPACE

class asCScriptFunction;

// Statistics gathered by the JIT compiler
struct SJITStatistics
{
	asUINT functionsCompiled;    // script functions successfully compiled
	asUINT functionsFailed;      // script functions that couldn't be compiled (they are interpreted)
	asUINT functionsReleased;    // compiled functions released again
	asUINT instructionsCompiled; // bytecode instructions translated to native code
	asUINT instructionsBailed;   // bytecode instructions that always return control to the VM
	asUINT callsInlined;         // script calls whose function was compiled in place, see SetMaxInlineSize
	size_t codeSize;             // total size of the native code currently held
	asUINT functionsAOT;         // script functions that use the code generated ahead of time, see AddAOTFunctions
	asUINT functionsDeferred;    // script functions whose compilation was deferred, see SetCompileThresholds
	asUINT functionsRecompiled;  // compiled functions compiled again with the call targets seen, see SetProfileThreshold
	asUINT functionsForLineCallbacks; // compiled functions compiled again with the checks at every statement, see JIT_CHECK_EVERY_STATEMENT
};

// Where a container keeps its elements, see CJITCompiler::AddIndexer and
// AddLengthQuery. The object points to a buffer, which holds the number of elements
// and then the elements
struct SJITIndexer
{
	int bufferOffset; // offset in the object of the pointer to the buffer, which may be null
	int lengthOffset; // offset in the buffer of the number of elements, an asUINT
	int dataOffset;   // offset in the buffer of the first element
};

// Callback used to decide if a function should be JIT compiled
typedef bool (*JITCompileFilterFunc_t)(asIScriptFunction *func, void *userParam);

// A function generated ahead of time, see CJITCompiler::SetAOTOutput
typedef int (*JITAOTFunction_t)(asSVMRegisters *regs, asPWORD jitArg, asUINT callLimit, asDWORD *stackPointer);
struct SJITAOTFunction
{
	asQWORD          key0; // identifies the bytecode that the function was generated for
	asQWORD          key1;
	JITAOTFunction_t func;
};

#ifdef AS_JIT_AOT_TABLE
// The functions generated ahead of time that the CMake option AS_JIT_AOT_DIR builds
// into the library, for CJITCompiler::AddAOTFunctions
extern const SJITAOTFunction g_jitAOTFunctions[];
extern const asUINT          g_jitAOTFunctionCount;
#endif

// The JIT compiler translates AngelScript bytecode to native machine code with
// the help of the AsmJit library. It implements the version 1 JIT interface, so
// the application only needs to create an instance and register it with the
// engine before compiling any scripts:
//
//   engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
//   engine->SetJITCompiler(jit);
//
// The compiler must outlive the engine, as the engine calls back into it when
// the script functions are destroyed.
class CJITCompiler : public asIJITCompiler
{
public:
	enum EFlags
	{
		JIT_NO_SUSPEND        = 0x01, // don't check for suspension/line callbacks at statement boundaries
		JIT_NO_SCRIPT_CALLS   = 0x02, // return to the VM for script-to-script calls instead of calling natively
		JIT_NO_REGISTER_CACHE = 0x04, // keep all local variables in memory
		JIT_SYNC_EVERY_INSTR  = 0x08, // update the VM registers after every instruction (debugging aid)
		JIT_LOG               = 0x10, // log the bytecode and generated code to the log file

		// Registered functions with simple signatures are called directly with
		// their native calling convention instead of through the engine, which is
		// much faster. C++ exceptions thrown by them are still turned into script
		// exceptions, but that needs unwind information for the generated code,
		// which is only available on some platforms (see CJITUnwindInfo). Elsewhere
		// the direct calls are only made with this flag, and the exceptions can
		// then not pass through the generated code
		JIT_DIRECT_SYSTEM_CALLS = 0x20,

		// Never call registered functions directly
		JIT_NO_DIRECT_SYSTEM_CALLS = 0x40,

		// Always call the script functions instead of compiling small ones in place
		JIT_NO_INLINE = 0x80,

		// Only use the functions generated ahead of time, see AddAOTFunctions, and
		// leave the others to the VM
		JIT_AOT_ONLY = 0x100,

		// Check for suspension and line callbacks at every statement like the VM.
		// Otherwise the code only checks for them where they may have been requested
		// since the last check, i.e. on entry, after calls, and in loops, which is
		// faster, and the functions executed while a line callback is set are compiled
		// again with the checks at every statement. Set this if the line callbacks
		// are always set, e.g. for timeouts, so that the functions are compiled once
		JIT_CHECK_EVERY_STATEMENT = 0x200
	};

	CJITCompiler(asDWORD flags = 0);
	virtual ~CJITCompiler();

	// Returns true if the JIT compiler can generate code for the current CPU
	static bool IsSupported();

	// asIJITCompiler
	virtual int  CompileFunction(asIScriptFunction *function, asJITFunction *output);
	virtual void ReleaseJITFunction(asJITFunction func);

	// Configuration (should be set before any function is compiled)
	void    SetFlags(asDWORD flags);
	asDWORD GetFlags() const;

	// Where to write the log when JIT_LOG is set. If a function name filter is
	// given only functions whose name contains the string are logged
	void SetLogFile(FILE *file, const char *funcNameFilter = 0);

	// Only compile the functions for which the filter returns true
	void SetCompileFilter(JITCompileFilterFunc_t filter, void *userParam);

	// Maximum depth of nested native script-to-script calls. Deeper calls are
	// left to the VM, which unwinds the machine stack. Default is 256
	void SetNativeCallDepth(asUINT depth);

	// Force the listed instructions to always return control to the VM.
	// This is a debugging aid to bisect problems in the code generation
	void SetBailInstructions(const asEBCInstr *instructions, asUINT count);

	// Largest bytecode size (in dwords) that will be compiled
	void SetMaxFunctionSize(asUINT sizeInDWords);

	// Largest bytecode size (in dwords) of the script functions that are compiled
	// in place of their calls. The functions that they call must be compiled in place
	// in theirs, down to 4 levels of calls, and recursive calls are not. The methods
	// called through interfaces and virtual calls are compiled in place for the only
	// class of the module that implements them, for the possible classes of a directly
	// pushed handle of known type, or for the classes that inherit a virtual method;
	// the objects of other classes call them. Each function
	// inlines at most 16 times the size, and each function that is compiled in place
	// 4 times the size. The functions are still compiled on their own for the other
	// calls. Default is 64, 0 disables inlining like JIT_NO_INLINE
	void SetMaxInlineSize(asUINT sizeInDWords);

	// Maximum number of variables kept in registers. More variables increase the
	// register allocator's work and may be spilled to the native stack. The default
	// is 24, and 0 disables the cache like JIT_NO_REGISTER_CACHE
	void SetMaxCachedSlots(asUINT count);

	// Tiered compilation. With a call threshold the functions aren't compiled when the
	// module is built, but when they have been called that many times, or when one of
	// their loops has run that many iterations, in which case the compiled code goes on
	// with the loop. The VM executes the functions until then. This saves the time and
	// the memory for compiling the functions that are rarely executed. 0 calls compiles
	// all functions when the module is built, which is the default, and 0 iterations
	// doesn't count the loops. The thresholds are limited to 16383. The engine must use
	// this compiler itself, not one that forwards to it. Must be called before any
	// function is compiled. Returns a negative value on failure
	int SetCompileThresholds(asUINT calls, asUINT iterations);

	// Compiles the functions of the module that the tiered compilation has deferred,
	// which haven't reached their thresholds yet. Meant to be called from a thread of
	// its own while the application executes the scripts, so that the functions are
	// compiled in the background instead of at their first calls: the calls go on in
	// the VM until the code of a function is installed, and continue in it at the next
	// call or loop iteration, like when a threshold is reached. The module must not be
	// built again or discarded meanwhile. Returns the number of functions compiled, or
	// a negative value if the module is null
	int CompileDeferred(asIScriptModule *module);

	// Profiles. Virtual and interface calls note up to three receiver classes, and
	// function-pointer calls up to three targets, if a small module function could be
	// compiled in place for them or they have borrowable handle arguments. When the
	// calls of a function have been made that many times, the function is compiled
	// again if a call has seen a new module target. Methods are compiled in place for
	// the receiver classes seen, script functions for the function pointers that hold
	// them, and profiled script functions may borrow handle arguments after their
	// identity is checked. Deferred functions note targets
	// while the VM executes them too, so their first generated code can use them. The
	// calls not made yet go on profiling, so a function is compiled at most 3 times.
	// The call that has counted down goes on in the new code, and so do the next calls
	// of the function, and the old code is released with the function. Default is
	// 10000, 0 disables profiling
	void SetProfileThreshold(asUINT calls);

	// Ahead-of-time compilation. With an output directory the compiler generates C++
	// code for every function it is given, which WriteAOTOutput writes to the directory:
	// jit_aot_NNN.cpp with the functions, and jit_aot_functions.cpp with their table,
	// g_jitAOTFunctions. Built into the application, e.g. with the CMake option
	// AS_JIT_AOT_DIR, and added with AddAOTFunctions, the functions are used instead
	// of compiling the script functions with the same bytecode. They only depend on the
	// bytecode, not on the addresses of the functions, types, or variables, so any
	// engine and execution of the application that compiles the same scripts can use
	// them. The functions whose bytecode differs, e.g. as a script has changed, are
	// compiled as usual
	void SetAOTOutput(const char *directory);

	// Only writes the files that have changed, so that they aren't compiled again.
	// Returns a negative value on failure
	int WriteAOTOutput();

	// Must be called before any function is compiled. Returns a negative value on failure
	int AddAOTFunctions(const SJITAOTFunction *functions, asUINT count);

	// Indexers. The registered methods that return a reference to an element of a
	// container, like the opIndex of the arrays, are compiled in place as the loads of
	// the element, with the layout of the container, instead of being called. The
	// methods must be registered with asCALL_THISCALL for a template type with one
	// subtype, take a uint, and return a reference to the element of the index in the
	// buffer. The elements follow each other: the primitives with their size, the
	// handles as pointers, and the other objects as pointers to them. The method is
	// still called for a null buffer or an index out of range, to raise the exception.
	// JIT_AddScriptArrayIndexers adds the opIndex methods of CScriptArray. The code
	// generated ahead of time with indexers is only used with the same ones. Must be
	// called before any function is compiled. Returns a negative value on failure
	int AddIndexer(const asSFuncPtr &method, const SJITIndexer &indexer);

	// Length queries. The registered methods that return the number of elements of a
	// container as a uint, or whether it has none as a bool, like the length and
	// isEmpty methods of the arrays, are compiled in place as the load of the number
	// of elements, with the layout of the container, instead of being called. The
	// dataOffset of the layout isn't used. The methods must be registered with
	// asCALL_THISCALL and take no arguments. The method is still called for a null
	// buffer. JIT_AddScriptArrayIndexers adds the length and isEmpty methods of
	// CScriptArray. The code generated ahead of time with length queries is only
	// used with the same ones. Must be called before any function is compiled.
	// Returns a negative value on failure
	enum ELengthQuery
	{
		JIT_QUERY_LENGTH,   // the method returns the number of elements
		JIT_QUERY_IS_EMPTY  // the method returns whether the number of elements is 0
	};
	int AddLengthQuery(const asSFuncPtr &method, const SJITIndexer &container, ELengthQuery query);

	SJITStatistics GetStatistics() const;

	// Faster versions of asIScriptContext::Prepare and Execute, for the application
	// to call the script functions with. They have the same effects, and can be mixed
	// with the methods of the context, which set the arguments and get the return
	// value as usual. Prepare only resets what the last execution changed if it has
	// finished. Execute enters the compiled code of the function directly, instead of
	// through the VM, if the engine uses this compiler and no line callback is set.
	// Otherwise they call the methods of the context
	int Prepare(asIScriptContext *ctx, asIScriptFunction *func);
	int Execute(asIScriptContext *ctx);
	asUINT GetNativeCallDepth() const;

	// Memory functions for the engine that are much faster than the default ones for
	// the many small objects of the scripts. The blocks of up to 1 KB that are freed
	// are kept for reuse, and their memory isn't returned to the system. Each thread
	// keeps some of the blocks that it frees. The functions must be set before the
	// first engine is created, and not be reset while memory allocated with them is
	// in use:
	//
	//   asSetGlobalMemoryFunctions(CJITCompiler::AllocMemory, CJITCompiler::FreeMemory);
	static void *AllocMemory(size_t size);
	static void  FreeMemory(void *mem);

protected:
	friend asJITFunction JIT_GetNativeTarget(asCScriptFunction *func);
	struct SImpl;
	SImpl *m_impl;
};

// A script function bound to a context for the application to call it many times,
// faster than through CJITCompiler::Prepare and Execute: what those check and look
// up at every call is done once when the call is bound. Prepare and Execute have the
// same effects as the methods of the compiler. Primitive and address arguments may be
// set and return values read with the unchecked methods below, or all values with the
// methods of the context as usual. The call must be used by the thread that
// bound it, as it keeps the thread's list of active contexts; bind it again to use it
// from another thread.
// Prepare falls back to the compiler's Prepare unless the context is where the last
// call of the function left it, e.g. after the context has been used for another
// function, and Execute falls back to the compiler's Execute unless the context has
// been prepared for the function and the function has been compiled, so the calls
// stay correct however the context is used
class CJITCall
{
public:
	CJITCall();

	// Binds the call to the context and the function. Returns a negative value without
	// a compiler or a context. Without a function, Prepare fails like the context's
	int Bind(CJITCompiler *compiler, asIScriptContext *ctx, asIScriptFunction *func);

	int Prepare();
	int Execute();

	// These skip the state, index, and type checks of asIScriptContext, and use the
	// argument offsets cached by Bind. Call them only after this call's Prepare has
	// succeeded and before its Execute, with the method that matches the argument.
	// SetObject is only for a bound method. Call it and SetArgObject at most once per
	// destination after each preparation; they retain or copy objects exactly like
	// the corresponding methods of asIScriptContext.
	void SetObject(void *obj);
	void SetArgByte(asUINT arg, asBYTE value)       { *reinterpret_cast<asBYTE*>(Argument(arg)) = value; }
	void SetArgWord(asUINT arg, asWORD value)       { *reinterpret_cast<asWORD*>(Argument(arg)) = value; }
	void SetArgDWord(asUINT arg, asDWORD value)     { *reinterpret_cast<asDWORD*>(Argument(arg)) = value; }
	void SetArgQWord(asUINT arg, asQWORD value)     { *reinterpret_cast<asQWORD*>(Argument(arg)) = value; }
	void SetArgFloat(asUINT arg, float value)       { *reinterpret_cast<float*>(Argument(arg)) = value; }
	void SetArgDouble(asUINT arg, double value)     { *reinterpret_cast<double*>(Argument(arg)) = value; }
	void SetArgAddress(asUINT arg, void *value)     { *reinterpret_cast<asPWORD*>(Argument(arg)) = asPWORD(value); }
	void SetArgObject(asUINT arg, void *obj);

	// These likewise skip the context's state and return type checks. Call them only
	// after Execute has returned asEXECUTION_FINISHED, with the method that matches the
	// return type. Returned objects remain owned by the context like those read through
	// asIScriptContext, and are invalidated when it is reused.
	asBYTE  GetReturnByte() const   { return *reinterpret_cast<asBYTE*>(m_returnValue); }
	asWORD  GetReturnWord() const   { return *reinterpret_cast<asWORD*>(m_returnValue); }
	asDWORD GetReturnDWord() const  { return *reinterpret_cast<asDWORD*>(m_returnValue); }
	asQWORD GetReturnQWord() const  { return *m_returnValue; }
	float   GetReturnFloat() const  { return *reinterpret_cast<float*>(m_returnValue); }
	double  GetReturnDouble() const { return *reinterpret_cast<double*>(m_returnValue); }
	void   *GetReturnAddress() const { return m_returnReference ? ReturnReference() : ReturnObject(); }
	void   *GetReturnObject() const  { return m_returnReference ? *reinterpret_cast<void**>(asPWORD(*m_returnValue)) : ReturnObject(); }
	void   *GetAddressOfReturnValue() const
	{
		if( m_returnObjectValue )
			return ReturnObject();
		if( m_returnObjectHandle )
			return m_returnObject;
		return m_returnValue;
	}

	asIScriptContext  *GetContext() const  { return m_ctx; }
	asIScriptFunction *GetFunction() const { return m_func; }

protected:
	struct SObjectArgument
	{
		asITypeInfo *copyType; // value objects are copied with this type
		int          addRef; // behaviour of non-funcdef handles, or 0
		bool         funcdef; // non-reference funcdef handles use their own AddRef
	};

	void *Argument(asUINT arg) const { return m_arguments + m_argOffsets[arg]; }
	void *ReturnReference() const { return *reinterpret_cast<void* const*>(m_returnValue); }
	// The context may have been prepared or resumed through its own interface,
	// which can move a return value on the stack since this call last prepared it.
	void *ReturnObject() const { return m_returnOnStack ? m_ctx->GetReturnObject() : *m_returnObject; }

	CJITCompiler      *m_compiler;
	asIScriptContext  *m_ctx;
	asIScriptFunction *m_func;
	void              *m_threadData; // asCThreadLocalData of the thread that bound the call
	asDWORD           *m_arguments;  // stack frame of the successful Prepare
	asQWORD           *m_returnValue; // value register of the bound context
	void             **m_returnObject; // object register of the bound context
	std::vector<asUINT> m_argOffsets; // dword offsets of the parameters in the stack frame
	std::vector<SObjectArgument> m_objectArgs; // ownership action cached for each parameter
	asUINT             m_limitWords; // words of call states that the native calls may push
	bool               m_scriptFunc; // the function is a script function, whose compiled code Execute enters
	bool               m_scriptObjectMethod; // SetObject must retain the method's script object
	bool               m_returnReference; // the return is a reference stored in the value register
	bool               m_returnOnStack; // the object return uses the hidden pointer in the stack frame
	bool               m_returnObjectValue; // the return is a non-reference object value
	bool               m_returnObjectHandle; // the return is a non-reference object handle
};

// Adds the indexers of the opIndex methods of CScriptArray to the compiler, see
// CJITCompiler::AddIndexer, and the length and isEmpty methods as length queries,
// see CJITCompiler::AddLengthQuery. The layout of the arrays is found by creating some in
// an engine of its own, which doesn't need the add-on to be changed. The function
// is in jit_scriptarray.cpp, which links with the add-on. Must be called before
// any function is compiled. Returns a negative value on failure
int JIT_AddScriptArrayIndexers(CJITCompiler *jit);

END_AS_NAMESPACE

#endif
