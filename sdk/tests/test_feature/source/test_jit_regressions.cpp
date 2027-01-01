// Regression tests for the JIT's host interfaces, AOT matching, and VM profiles.
#include "utils.h"
#include "../../../add_on/jit/jit.h"
#include "../../../add_on/jit/jit_aot.h"
#include "../../../add_on/jit/jit_cppgen.h"
#include "../../../add_on/scriptstdstring/scriptstdstring.h"
#include <atomic>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace TestJIT
{
namespace
{
static asIScriptFunction *g_callback = 0;
static asIScriptFunction *GetCallback() { return g_callback; }
static void GetCallbackGeneric(asIScriptGeneric *gen) { gen->SetReturnAddress(g_callback); }

static int ConsumeBool(bool value) { return value ? 1 : 0; }

static int g_suspendedValues = 0;
struct SSuspendedValue
{
	SSuspendedValue() : value(new int(42)) { g_suspendedValues++; }
	~SSuspendedValue() { delete value; g_suspendedValues--; }
	int *value;
};
static SSuspendedValue SuspendValue()
{
	asGetActiveContext()->Suspend();
	return SSuspendedValue();
}
static void DestructSuspendedValue(SSuspendedValue *value) { value->~SSuspendedValue(); }
static void ConstructSuspendedValue(SSuspendedValue *value) { new(value) SSuspendedValue(); }
static void AssignSuspendedValue(asIScriptGeneric *gen)
{
	SSuspendedValue *dst = static_cast<SSuspendedValue*>(gen->GetObject());
	*dst->value = *static_cast<SSuspendedValue*>(gen->GetArgAddress(0))->value;
	gen->SetReturnAddress(dst);
}

static bool TestSuspendedReturnCleanup(bool suiteEngine = false)
{
	bool fail = false;
	RET_ON_MAX_PORT;
	for( int mode = suiteEngine ? 3 : 0; mode < (suiteEngine ? 4 : 3); mode++ )
	{
		CJITCompiler jit(mode == 2 ? CJITCompiler::JIT_NO_DIRECT_SYSTEM_CALLS : CJITCompiler::JIT_DIRECT_SYSTEM_CALLS);
		asIScriptEngine *engine = mode == 3 ? asCreateScriptEngine() : (asCreateScriptEngine)(ANGELSCRIPT_VERSION);
		engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
		if( mode == 1 || mode == 2 ) engine->SetJITCompiler(&jit);
		COutStream messages;
		engine->SetMessageCallback(asMETHOD(COutStream, Callback), &messages, asCALL_THISCALL);
		int r = engine->RegisterObjectType("Value", sizeof(SSuspendedValue), asOBJ_VALUE | asOBJ_APP_CLASS_CD); assert( r >= 0 );
		r = engine->RegisterObjectBehaviour("Value", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(ConstructSuspendedValue), asCALL_CDECL_OBJLAST); assert( r >= 0 );
		r = engine->RegisterObjectBehaviour("Value", asBEHAVE_DESTRUCT, "void f()", asFUNCTION(DestructSuspendedValue), asCALL_CDECL_OBJLAST); assert( r >= 0 );
		r = engine->RegisterObjectMethod("Value", "Value &opAssign(const Value &in)", asFUNCTION(AssignSuspendedValue), asCALL_GENERIC); assert( r >= 0 );
		r = engine->RegisterGlobalFunction("Value suspendValue()", asFUNCTION(SuspendValue), asCALL_CDECL); assert( r >= 0 );
		asIScriptModule *mod = engine->GetModule("suspendedReturn", asGM_ALWAYS_CREATE);
		CJITCompiler *attached = static_cast<CJITCompiler*>(engine->GetJITCompiler());
		asUINT beforeAOT = attached ? attached->GetStatistics().functionsAOT : 0;
		mod->AddScriptSection("suspendedReturn", "void inner() { Value value = suspendValue(); } void run() { inner(); }");
		if( mod->Build() < 0 ) TEST_FAILED;
		else
		{
			if( suiteEngine && getenv("AS_JIT_REQUIRE_AOT") &&
				(!attached || attached->GetStatistics().functionsAOT - beforeAOT != mod->GetFunctionCount()) ) TEST_FAILED;
			for( int resume = 0; resume < 2; resume++ )
			{
				int before = g_suspendedValues;
				asIScriptContext *ctx = engine->CreateContext();
				ctx->Prepare(mod->GetFunctionByName("run"));
				if( ctx->Execute() != asEXECUTION_SUSPENDED || g_suspendedValues != before + 1 ) TEST_FAILED;
				if( resume ) { if( ctx->Execute() != asEXECUTION_FINISHED ) TEST_FAILED; }
				else ctx->Abort();
				ctx->Release();
				if( g_suspendedValues != before ) { PRINTF("Suspended return cleanup mode %d, resume %d\n", mode, resume); TEST_FAILED; }
			}
		}
		if( (mode == 1 || mode == 2) && (!jit.GetStatistics().functionsCompiled || jit.GetStatistics().functionsFailed) ) TEST_FAILED;
		engine->ShutDownAndRelease();
	}
	return fail;
}

static bool TestNativeBoolArguments(bool suiteEngine = false)
{
	bool fail = false;
	RET_ON_MAX_PORT;
	for( int mode = suiteEngine ? 3 : 0; mode < (suiteEngine ? 4 : 3); mode++ )
	{
		CJITCompiler jit(mode == 2 ? CJITCompiler::JIT_NO_DIRECT_SYSTEM_CALLS : CJITCompiler::JIT_DIRECT_SYSTEM_CALLS);
		asIScriptEngine *engine = mode == 3 ? asCreateScriptEngine() : (asCreateScriptEngine)(ANGELSCRIPT_VERSION);
		engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
		if( mode == 1 || mode == 2 ) engine->SetJITCompiler(&jit);
		int r = engine->RegisterGlobalFunction("int consume(bool)", asFUNCTION(ConsumeBool), asCALL_CDECL); assert( r >= 0 );
		asIScriptModule *mod = engine->GetModule("boolArgs", asGM_ALWAYS_CREATE);
		CJITCompiler *attached = static_cast<CJITCompiler*>(engine->GetJITCompiler());
		asUINT beforeAOT = attached ? attached->GetStatistics().functionsAOT : 0;
		mod->AddScriptSection("boolArgs", "int run(bool value) { return consume(value); }");
		if( mod->Build() < 0 ) TEST_FAILED;
		else
		{
			if( suiteEngine && getenv("AS_JIT_REQUIRE_AOT") &&
				(!attached || attached->GetStatistics().functionsAOT - beforeAOT != mod->GetFunctionCount()) ) TEST_FAILED;
			asIScriptContext *ctx = engine->CreateContext();
			for( asDWORD value = 0; value < 2; value++ )
			{
				ctx->Prepare(mod->GetFunctionByName("run"));
				// Only the low byte belongs to the bool. Native callers must not
				// pass the unused bytes of its script stack slot to the host ABI.
				*(asDWORD*)ctx->GetAddressOfArg(0) = 0x76543200 | value;
				if( ctx->Execute() != asEXECUTION_FINISHED || ctx->GetReturnDWord() != value ) TEST_FAILED;
			}
			ctx->Release();
		}
		if( (mode == 1 || mode == 2) && (!jit.GetStatistics().functionsCompiled || jit.GetStatistics().functionsFailed) ) TEST_FAILED;
		engine->ShutDownAndRelease();
	}
	return fail;
}

static int ConsumeNarrow(signed char a, short b, asBYTE c, asWORD d) { return a + b * 3 + c * 5 + d * 7; }
static int ConsumeNarrowStack(int, int, int, int, int, int, int, int, signed char a, short b, asBYTE c, asWORD d, signed char e)
{
	return a + b * 3 + c * 5 + d * 7 + e * 11;
}

// The script stack holds only the bytes of the 8 and 16 bit integers. The native callers
// must extend them by their sign, in registers and on the stack
static bool TestNativeNarrowArguments(bool suiteEngine = false)
{
	bool fail = false;
	RET_ON_MAX_PORT;
	for( int mode = suiteEngine ? 3 : 0; mode < (suiteEngine ? 4 : 3); mode++ )
	{
		CJITCompiler jit(mode == 2 ? CJITCompiler::JIT_NO_DIRECT_SYSTEM_CALLS : CJITCompiler::JIT_DIRECT_SYSTEM_CALLS);
		asIScriptEngine *engine = mode == 3 ? asCreateScriptEngine() : (asCreateScriptEngine)(ANGELSCRIPT_VERSION);
		engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
		if( mode == 1 || mode == 2 ) engine->SetJITCompiler(&jit);
		int r = engine->RegisterGlobalFunction("int consume(int8, int16, uint8, uint16)", asFUNCTION(ConsumeNarrow), asCALL_CDECL); assert( r >= 0 );
		r = engine->RegisterGlobalFunction("int consumeStack(int, int, int, int, int, int, int, int, int8, int16, uint8, uint16, int8)", asFUNCTION(ConsumeNarrowStack), asCALL_CDECL); assert( r >= 0 );
		asIScriptModule *mod = engine->GetModule("narrowArgs", asGM_ALWAYS_CREATE);
		CJITCompiler *attached = static_cast<CJITCompiler*>(engine->GetJITCompiler());
		asUINT beforeAOT = attached ? attached->GetStatistics().functionsAOT : 0;
		mod->AddScriptSection("narrowArgs",
			"int run(int8 a, int16 b, uint8 c, uint16 d) { return consume(a, b, c, d); } \n"
			"int runStack(int8 a, int16 b, uint8 c, uint16 d) { return consumeStack(1, 2, 3, 4, 5, 6, 7, 8, a, b, c, d, a); } \n");
		if( mod->Build() < 0 ) TEST_FAILED;
		else
		{
			if( suiteEngine && getenv("AS_JIT_REQUIRE_AOT") &&
				(!attached || attached->GetStatistics().functionsAOT - beforeAOT != mod->GetFunctionCount()) ) TEST_FAILED;
			asIScriptContext *ctx = engine->CreateContext();
			for( int negative = 0; negative < 2; negative++ )
			{
				int a = negative ? -3 : 3, b = negative ? -300 : 300, c = negative ? 253 : 3, d = negative ? 65000 : 300;
				for( int stack = 0; stack < 2; stack++ )
				{
					ctx->Prepare(mod->GetFunctionByName(stack ? "runStack" : "run"));
					*(asDWORD*)ctx->GetAddressOfArg(0) = 0x76543200 | (a & 0xFF);
					*(asDWORD*)ctx->GetAddressOfArg(1) = 0x76540000 | (b & 0xFFFF);
					*(asDWORD*)ctx->GetAddressOfArg(2) = 0x76543200 | c;
					*(asDWORD*)ctx->GetAddressOfArg(3) = 0x76540000 | d;
					int expected = a + b * 3 + c * 5 + d * 7 + (stack ? a * 11 : 0);
					if( ctx->Execute() != asEXECUTION_FINISHED || int(ctx->GetReturnDWord()) != expected )
					{
						PRINTF("Narrow arguments mode %d, negative %d, stack %d: got %d, expected %d\n", mode, negative, stack, int(ctx->GetReturnDWord()), expected);
						TEST_FAILED;
					}
				}
			}
			ctx->Release();
		}
		if( (mode == 1 || mode == 2) && (!jit.GetStatistics().functionsCompiled || jit.GetStatistics().functionsFailed) ) TEST_FAILED;
		engine->ShutDownAndRelease();
	}
	return fail;
}

static bool TestFuncdefAutoHandle()
{
	bool fail = false;
	RET_ON_MAX_PORT;
	// Both the direct call and the VM fallback must accept a null funcdef handle.
	for( int mode = 0; mode < 7; mode++ )
	{
		CJITCompiler jit(mode == 2 ? CJITCompiler::JIT_NO_DIRECT_SYSTEM_CALLS : CJITCompiler::JIT_DIRECT_SYSTEM_CALLS);
		asIScriptEngine *engine = (asCreateScriptEngine)(ANGELSCRIPT_VERSION);
		engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
		if( mode && mode < 5 ) engine->SetJITCompiler(&jit);
		int r = engine->RegisterFuncdef("void Callback()"); assert( r >= 0 );
		bool generic = mode == 4 || mode == 6;
		r = engine->RegisterGlobalFunction("Callback@+ getCb()", generic ? asFUNCTION(GetCallbackGeneric) : asFUNCTION(GetCallback), generic ? asCALL_GENERIC : asCALL_CDECL); assert( r >= 0 );
		asIScriptModule *mod = engine->GetModule("test", asGM_ALWAYS_CREATE);
		mod->AddScriptSection("test", "void callback() {} bool run() { Callback@ cb = getCb(); if(cb !is null) cb(); return cb is null; }");
		if( mod->Build() < 0 ) TEST_FAILED;
		else
		{
			// Non-null handles must be retained through the funcdef behaviour, too.
			g_callback = mode >= 3 ? mod->GetFunctionByName("callback") : 0;
			asIScriptContext *ctx = engine->CreateContext();
			ctx->Prepare(mod->GetFunctionByName("run"));
			if( ctx->Execute() != asEXECUTION_FINISHED || bool(ctx->GetReturnByte()) != (mode < 3) ) TEST_FAILED;
			ctx->Release();
			g_callback = 0;
		}
		if( mode && mode < 5 && (jit.GetStatistics().functionsCompiled == 0 || jit.GetStatistics().functionsFailed) ) TEST_FAILED;
		engine->ShutDownAndRelease();
	}
	return fail;
}

struct SSmall { asBYTE value; };
struct SLarge { asDWORD value; };
static asDWORD TakeSmall(SSmall value) { return value.value; }
static asDWORD TakeLarge(SLarge value) { return value.value; }
// Only used to check which table entry is selected at build time.
static int AOTMarker(asSVMRegisters *, asPWORD, asUINT, asDWORD *) { return 0; }

static bool TestAOTArgumentSize()
{
	bool fail = false;
	RET_ON_MAX_PORT;
	if( CJITCppGen::GetABI() == 0 ) return false;
	SJITAOTKey small = {};
	// The last pass must still match code for an identical registration.
	for( int pass = 0; pass < 3; pass++ )
	{
		CJITCompiler jit;
		if( pass )
		{
			SJITAOTFunction aot = { small.key0, small.key1, AOTMarker };
			if( jit.AddAOTFunctions(&aot, 1) < 0 ) TEST_FAILED;
		}
		asIScriptEngine *engine = (asCreateScriptEngine)(ANGELSCRIPT_VERSION);
		engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
		engine->SetJITCompiler(&jit);
		bool large = pass == 1;
		int r = engine->RegisterObjectType("A", large ? sizeof(SLarge) : sizeof(SSmall),
			asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS | asOBJ_APP_CLASS_ALLINTS); assert( r >= 0 );
		r = engine->RegisterGlobalFunction("uint take(A)", large ? asFUNCTION(TakeLarge) : asFUNCTION(TakeSmall), asCALL_CDECL); assert( r >= 0 );
		asIScriptModule *mod = engine->GetModule("test", asGM_ALWAYS_CREATE);
		mod->AddScriptSection("test", "uint run(const A &in a) { return take(a); }");
		if( mod->Build() < 0 ) TEST_FAILED;
		else
		{
			CJITByteCode code;
			if( code.Decode(reinterpret_cast<asCScriptFunction*>(mod->GetFunctionByName("run"))) < 0 ) TEST_FAILED;
			SJITAOTKey key = JIT_GetAOTKey(code, 0);
			if( pass == 0 ) small = key;
			else if( large )
			{
				if( (small.key0 == key.key0 && small.key1 == key.key1) || jit.GetStatistics().functionsAOT != 0 ) TEST_FAILED;
				else
				{
					asIScriptContext *ctx = engine->CreateContext();
					SLarge value = { 0x12345678 };
					ctx->Prepare(mod->GetFunctionByName("run"));
					ctx->SetArgObject(0, &value);
					if( ctx->Execute() != asEXECUTION_FINISHED || ctx->GetReturnDWord() != value.value ) TEST_FAILED;
					ctx->Release();
				}
			}
			else if( small.key0 != key.key0 || small.key1 != key.key1 || jit.GetStatistics().functionsAOT != 1 ) TEST_FAILED;
		}
		engine->ShutDownAndRelease();
	}
	return fail;
}

static bool TestPrepareStackGrowth()
{
	bool fail = false;
	const asUINT limits[] = { 64, 192, 512 };
	for( asUINT n = 0; n < sizeof(limits) / sizeof(limits[0]); n++ )
	{
		int expected = 0;
		std::string exception;
		for( int mode = 0; mode < 3; mode++ )
		{
			CJITCompiler jit;
			asIScriptEngine *engine = (asCreateScriptEngine)(ANGELSCRIPT_VERSION);
			engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
			engine->SetEngineProperty(asEP_INIT_STACK_SIZE, 64);
			engine->SetEngineProperty(asEP_MAX_STACK_SIZE, limits[n]);
			engine->SetJITCompiler(&jit);
			asIScriptModule *mod = engine->GetModule("test", asGM_ALWAYS_CREATE);
			mod->AddScriptSection("test", "void small() {} void big(int,int,int,int,int,int,int,int,int,int,int,int,int,int,int,int) {}");
			if( mod->Build() < 0 ) TEST_FAILED;
			else
			{
				asIScriptContext *ctx = engine->CreateContext();
				ctx->Prepare(mod->GetFunctionByName("small"));
				if( ctx->Execute() != asEXECUTION_FINISHED ) TEST_FAILED;
				asIScriptFunction *func = mod->GetFunctionByName("big");
				CJITCall call;
				call.Bind(&jit, ctx, func);
				int r = mode == 0 ? ctx->Prepare(func) : mode == 1 ? jit.Prepare(ctx, func) : call.Prepare();
				std::string info = ctx->GetExceptionFunction() ? ctx->GetExceptionFunction()->GetName() : "";
				if( mode == 0 ) { expected = r; exception = info; }
				else if( r != expected || info != exception ) TEST_FAILED;
				if( r >= 0 && ctx->Execute() != asEXECUTION_FINISHED ) TEST_FAILED;
				ctx->Release();
			}
			engine->ShutDownAndRelease();
		}
	}
	return fail;
}

static bool TestBoundReturnObject()
{
	bool fail = false;
	CJITCompiler jit;
	asIScriptEngine *engine = (asCreateScriptEngine)(ANGELSCRIPT_VERSION);
	engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
	engine->SetJITCompiler(&jit);
	RegisterStdString(engine);
	asIScriptModule *mod = engine->GetModule("test", asGM_ALWAYS_CREATE);
	mod->AddScriptSection("test", "string result() { return 'ok'; } class C { string result() { return 'ok'; } } void other(int,int,int,int) {} ");
	if( mod->Build() < 0 ) TEST_FAILED;
	else
	{
		asITypeInfo *type = mod->GetTypeInfoByName("C");
		void *object = engine->CreateScriptObject(type);
		for( int method = 0; method < 2; method++ )
		{
			asIScriptContext *ctx = engine->CreateContext();
			asIScriptFunction *func = method ? type->GetMethodByDecl("string result()") : mod->GetFunctionByName("result");
			CJITCall call;
			call.Bind(&jit, ctx, func);
			for( int mode = 0; mode < 4; mode++ )
			{
				int r = mode == 1 ? call.Prepare() : mode == 2 ? jit.Prepare(ctx, func) : ctx->Prepare(func);
				if( r < 0 ) { TEST_FAILED; break; }
				if( method ) ctx->SetObject(object);
				r = mode == 3 ? ctx->Execute() : call.Execute();
				void *value = ctx->GetReturnObject();
				if( r != asEXECUTION_FINISHED || value == 0 || *(std::string*)value != "ok" ||
					call.GetReturnObject() != value || call.GetReturnAddress() != value || call.GetAddressOfReturnValue() != value ) TEST_FAILED;
				ctx->Prepare(mod->GetFunctionByName("other"));
				if( ctx->Execute() != asEXECUTION_FINISHED ) TEST_FAILED;
			}
			ctx->Release();
		}
		engine->ReleaseScriptObject(object, type);
	}
	engine->ShutDownAndRelease();
	return fail;
}

static bool TestConcurrentVMProfiles()
{
	bool fail = false;
	if( strstr(asGetLibraryOptions(), "AS_NO_THREADS") ) return false;
	// Without background compilation, both threads fill the same VM profile cells.
	// With it, the compiler also snapshots the profiles while the scripts run.
	for( int background = 0; background < 2; background++ )
	{
		CJITCompiler jit;
		jit.SetCompileThresholds(16383, 0);
		asIScriptEngine *engine = (asCreateScriptEngine)(ANGELSCRIPT_VERSION);
		engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
		engine->SetEngineProperty(asEP_AUTO_GARBAGE_COLLECT, false);
		engine->SetJITCompiler(&jit);
		asIScriptModule *mod = engine->GetModule("test", asGM_ALWAYS_CREATE);
		std::ostringstream script;
		script << "interface I { int f(); } class A : I { int f(){return 1;} } class B : I { int f(){return 2;} } "
			"funcdef int F(); int one(){return 1;} int two(){return 2;} void warm(){} ";
		const int count = 32;
		for( int n = 0; n < count; n++ )
			script << "int run" << n << "(I@ o, F@ fn){return o.f()+fn();} ";
		mod->AddScriptSection("test", script.str().c_str());
		if( mod->Build() < 0 ) { TEST_FAILED; engine->ShutDownAndRelease(); continue; }
		std::vector<asIScriptFunction*> funcs;
		for( int n = 0; n < count; n++ )
		{
			std::ostringstream name; name << "run" << n;
			funcs.push_back(mod->GetFunctionByName(name.str().c_str()));
		}
		asIScriptFunction *warm = mod->GetFunctionByName("warm");
		asIScriptFunction *targets[] = { mod->GetFunctionByName("one"), mod->GetFunctionByName("two") };
		// Keep the application's handles alive throughout background compilation.
		for( int t = 0; t < 2; t++ ) targets[t]->AddRef();
		asITypeInfo *types[] = { mod->GetTypeInfoByName("A"), mod->GetTypeInfoByName("B") };
		void *objects[] = { engine->CreateScriptObject(types[0]), engine->CreateScriptObject(types[1]) };
		std::mutex setup;
		std::atomic<int> ready(0);
		std::atomic<bool> start(false);
		int errors[2] = { 0, 0 };
		std::thread workers[2];
		for( int t = 0; t < 2; t++ ) workers[t] = std::thread([&, t]()
		{
			asIScriptContext *ctx;
			{
				// The suite's allocation tracker and the engine's function GC flags
				// require serial setup and teardown. Only execution is concurrent.
				std::lock_guard<std::mutex> lock(setup);
				ctx = engine->CreateContext();
				ctx->Prepare(warm);
				ctx->Execute();
			}
			ready++;
			while( !start.load() ) std::this_thread::yield();
			for( int repeat = 0; repeat < 8; repeat++ ) for( int n = 0; n < count; n++ )
			{
				{
					std::lock_guard<std::mutex> lock(setup);
					ctx->Prepare(funcs[n]);
					ctx->SetArgObject(0, objects[t]);
					ctx->SetArgObject(1, targets[t]);
				}
				if( ctx->Execute() != asEXECUTION_FINISHED || ctx->GetReturnDWord() != asDWORD(2 * (t + 1)) ) errors[t]++;
			}
			std::lock_guard<std::mutex> lock(setup);
			ctx->Release();
			asThreadCleanup();
		});
		while( ready.load() < 2 ) std::this_thread::yield();
		start = true;
		int compiled = background ? jit.CompileDeferred(mod) : 0;
		for( int t = 0; t < 2; t++ ) workers[t].join();
		if( errors[0] || errors[1] || (background && compiled <= 0) || jit.GetStatistics().functionsFailed ) TEST_FAILED;
		for( int t = 0; t < 2; t++ ) engine->ReleaseScriptObject(objects[t], types[t]);
		for( int t = 0; t < 2; t++ ) targets[t]->Release();
		engine->ShutDownAndRelease();
	}
	return fail;
}

static void ContextAction(asIScriptGeneric *gen)
{
	asIScriptContext *ctx = asGetActiveContext();
	if( gen->GetArgDWord(0) == 1 ) ctx->SetException("requested");
	if( gen->GetArgDWord(0) == 2 ) ctx->Suspend();
	if( gen->GetArgDWord(0) == 3 ) ctx->Abort();
}
}

// The three host entry points must make the same state transitions, including
// reuse after an exception, an abort, an unexecuted preparation, and suspension.
bool TestContextTransitions()
{
	bool fail = false;
	for( int mode = 0; mode < 3; mode++ )
	{
		CJITCompiler fallback;
		asIScriptEngine *engine = asCreateScriptEngine();
		CJITCompiler *attached = static_cast<CJITCompiler*>(engine->GetJITCompiler());
		CJITCompiler &jit = attached ? *attached : fallback;
		CBufferedOutStream messages;
		engine->SetMessageCallback(asMETHOD(CBufferedOutStream, Callback), &messages, asCALL_THISCALL);
		engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
		engine->RegisterGlobalFunction("void action(int)", asFUNCTION(ContextAction), asCALL_GENERIC);
		RegisterStdString(engine);
		asUINT before = jit.GetStatistics().functionsAOT;
		asIScriptModule *mod = engine->GetModule("test", asGM_ALWAYS_CREATE);
		mod->AddScriptSection("test", "string run(int n) { action(n); return 'ready'; } "
			"int caught() { try { action(1); } catch {} return 42; } void other() {} ");
		if( mod->Build() < 0 ) { TEST_FAILED; engine->ShutDownAndRelease(); continue; }
		if( getenv("AS_JIT_REQUIRE_AOT") && (!attached || jit.GetStatistics().functionsAOT - before != mod->GetFunctionCount()) ) TEST_FAILED;
		asIScriptContext *ctx = engine->CreateContext();
		asIScriptFunction *func = mod->GetFunctionByName("run");
		CJITCall call;
		call.Bind(&jit, ctx, func);
		auto prepare = [&]() { return mode == 0 ? ctx->Prepare(func) : mode == 1 ? jit.Prepare(ctx, func) : call.Prepare(); };
		auto execute = [&]() { return mode == 0 ? ctx->Execute() : mode == 1 ? jit.Execute(ctx) : call.Execute(); };
		const int actions[] = { 0, 1, 0, 3, 0, 2, 0 };
		for( size_t n = 0; n < sizeof(actions) / sizeof(actions[0]); n++ )
		{
			if( prepare() < 0 || ctx->GetState() != asEXECUTION_PREPARED || ctx->GetExceptionFunction() != 0 ||
				strcmp(ctx->GetExceptionString(), "") != 0 ) TEST_FAILED;
			ctx->SetArgDWord(0, actions[n]);
			int result = execute();
			int expected = actions[n] == 1 ? asEXECUTION_EXCEPTION : actions[n] == 2 ? asEXECUTION_SUSPENDED :
				actions[n] == 3 ? asEXECUTION_ABORTED : asEXECUTION_FINISHED;
			if( result != expected || ctx->GetState() != expected ) TEST_FAILED;
			if( actions[n] == 1 && (strcmp(ctx->GetExceptionString(), "requested") || ctx->GetExceptionFunction() != func) ) TEST_FAILED;
			if( actions[n] == 2 )
			{
				if( prepare() != asCONTEXT_ACTIVE || ctx->GetState() != asEXECUTION_SUSPENDED ) TEST_FAILED;
				result = execute();
				if( result != asEXECUTION_FINISHED ) TEST_FAILED;
			}
			if( result == asEXECUTION_FINISHED && (!ctx->GetReturnObject() || *(std::string*)ctx->GetReturnObject() != "ready") ) TEST_FAILED;
		}
		// Mix entry points after a caught exception and while already prepared.
		ctx->Prepare(mod->GetFunctionByName("caught"));
		if( jit.Execute(ctx) != asEXECUTION_FINISHED || ctx->GetReturnDWord() != 42 || ctx->GetExceptionFunction() == 0 ) TEST_FAILED;
		if( prepare() < 0 || ctx->GetExceptionFunction() != 0 ) TEST_FAILED;
		ctx->SetArgDWord(0, 1);
		if( prepare() < 0 || execute() != asEXECUTION_FINISHED ) TEST_FAILED; // arguments reset to zero
		if( jit.Prepare(ctx, mod->GetFunctionByName("other")) < 0 || ctx->Execute() != asEXECUTION_FINISHED ) TEST_FAILED;
		if( prepare() < 0 || execute() != asEXECUTION_FINISHED ) TEST_FAILED;
		ctx->Release();
		engine->ShutDownAndRelease();
	}
	return fail;
}

bool TestNativeCallContracts()
{
	bool fail = TestSuspendedReturnCleanup(true);
	fail = TestNativeBoolArguments(true) || fail;
	return TestNativeNarrowArguments(true) || fail;
}

bool TestRegressions()
{
	bool fail = false;
	fail = TestSuspendedReturnCleanup() || fail;
	fail = TestNativeBoolArguments() || fail;
	fail = TestNativeNarrowArguments() || fail;
	fail = TestFuncdefAutoHandle() || fail;
	fail = TestAOTArgumentSize() || fail;
	fail = TestPrepareStackGrowth() || fail;
	fail = TestBoundReturnObject() || fail;
	fail = TestConcurrentVMProfiles() || fail;
	fail = TestContextTransitions() || fail;
	return fail;
}
}
