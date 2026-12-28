// Public-interface contracts run in the VM, JIT, and a separately built AOT binary.
#include "utils.h"
#include "../../../add_on/jit/jit.h"

namespace TestJIT
{
bool TestContextTransitions();
bool TestNativeCallContracts();
namespace
{
struct ByteValue { asBYTE value; };
struct WordValue { asDWORD value; };
struct Ints { asDWORD a, b, c; };
struct Floats { float a, b, c; };
struct Large { asQWORD a, b, c; };
struct Receiver { int Add(int value) { return value + 7; } };
struct Ref
{
	int refs;
	void AddRef() { refs++; }
	void Release() { refs--; }
};
static Ref reference = { 1 };
static asIScriptFunction *callback = 0;
static int hits = 0;
static void Hit() { hits++; }
static asIScriptFunction *Callback() { return callback; }
static asIScriptFunction *NullCallback() { return 0; }
static Ref *GetRef() { return &reference; }
static void TakeRef(Ref *) {}
static asDWORD TakeByte(ByteValue v) { return v.value; }
static asDWORD TakeWord(WordValue v) { return v.value; }
static asDWORD TakeInts(Ints v) { return v.a + v.b + v.c; }
static float TakeFloats(Floats v) { return v.a + v.b + v.c; }
static Ints ReturnInts() { Ints v = { 11, 13, 17 }; return v; }
static Floats ReturnFloats() { Floats v = { 1, 2, 4 }; return v; }
static Large ReturnLarge() { Large v = { 19, 23, 29 }; return v; }
static int First(Receiver *obj, int n) { return obj->Add(n); }
static int Last(int n, Receiver *obj) { return obj->Add(n); }
static asDWORD VarType(void *p, int type) { return type == asTYPEID_UINT32 ? *(asDWORD*)p : 0; }
static double Mixed(asBYTE a, asWORD b, asDWORD c, asQWORD d, float e, double f)
{
	return a + b + c + double(d) + e + f;
}

static bool RequireAOT() { return getenv("AS_JIT_REQUIRE_AOT") != 0; }

template<int N> static bool CheckCopy(asIScriptContext *ctx, asIScriptFunction *func)
{
	bool fail = false;
	asBYTE source[N];
	struct { asBYTE before, bytes[N], after; } dest;
	memset(&dest, 0xA5, sizeof(dest));
	for( int i = 0; i < N; i++ ) source[i] = asBYTE(i + 1);
	if( ctx->Prepare(func) < 0 ) return true;
	ctx->SetArgObject(0, dest.bytes);
	ctx->SetArgObject(1, source);
	if( ctx->Execute() != asEXECUTION_FINISHED || memcmp(dest.bytes, source, N) ||
		dest.before != 0xA5 || dest.after != 0xA5 ) TEST_FAILED;
	return fail;
}

static bool TestExactCopies(asIScriptEngine *engine, CJITCompiler *jit)
{
	bool fail = false;
	engine->SetEngineProperty(asEP_ALLOW_UNSAFE_REFERENCES, true);
	const int sizes[] = { 1, 3, 5, 7 };
	std::string script;
	for( unsigned i = 0; i < sizeof(sizes)/sizeof(sizes[0]); i++ )
	{
		char type[20], decl[100];
		snprintf(type, sizeof(type), "Odd%d", sizes[i]);
		if( engine->RegisterObjectType(type, sizes[i], asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS) < 0 ) TEST_FAILED;
		snprintf(decl, sizeof(decl), "void copy%d(%s &inout d, const %s &in s) { d = s; }\n", sizes[i], type, type);
		script += decl;
	}
	CBytecodeStream stream("copies");
	for( int loaded = 0; loaded < 2; loaded++ )
	{
		asUINT before = jit ? jit->GetStatistics().functionsAOT : 0;
		asIScriptModule *mod = engine->GetModule(loaded ? "copies-loaded" : "copies", asGM_ALWAYS_CREATE);
		int r;
		if( loaded ) r = mod->LoadByteCode(&stream);
		else { mod->AddScriptSection("copies", script.c_str()); r = mod->Build(); }
		if( r < 0 ) { TEST_FAILED; continue; }
		if( RequireAOT() && (!jit || jit->GetStatistics().functionsAOT - before != mod->GetFunctionCount()) ) TEST_FAILED;
		if( !loaded && mod->SaveByteCode(&stream) < 0 ) TEST_FAILED;
		asIScriptContext *ctx = engine->CreateContext();
		fail = CheckCopy<1>(ctx, mod->GetFunctionByName("copy1")) || fail;
		fail = CheckCopy<3>(ctx, mod->GetFunctionByName("copy3")) || fail;
		fail = CheckCopy<5>(ctx, mod->GetFunctionByName("copy5")) || fail;
		fail = CheckCopy<7>(ctx, mod->GetFunctionByName("copy7")) || fail;
		ctx->Release();
	}
	return fail;
}
}

bool TestAOTContracts()
{
	bool fail = false;
	RET_ON_MAX_PORT;
	bool mismatch = getenv("AS_JIT_AOT_MISMATCH") != 0;
	// A second engine changes function ids and object addresses while reusing the
	// same compiled table. No engine-local identity may be captured by AOT output.
	for( int pass = 0; pass < 2; pass++ )
	{
		asIScriptEngine *engine = asCreateScriptEngine();
		CBufferedOutStream messages;
		engine->SetMessageCallback(asMETHOD(CBufferedOutStream, Callback), &messages, asCALL_THISCALL);
		CJITCompiler *jit = static_cast<CJITCompiler*>(engine->GetJITCompiler());
		int r;
#define REGISTER(expression) do { r = (expression); if( r < 0 ) { PRINTF("%s\n%s", #expression, messages.buffer.c_str()); TEST_FAILED; } } while(0)
		if( pass ) REGISTER(engine->RegisterGlobalFunction("void extraRegistration()", asFUNCTION(Hit), asCALL_CDECL));
		REGISTER(engine->RegisterObjectType("Ints", sizeof(Ints), asOBJ_VALUE | asOBJ_POD | asGetTypeTraits<Ints>() | asOBJ_APP_CLASS_ALLINTS));
		REGISTER(engine->RegisterObjectType("Floats", sizeof(Floats), asOBJ_VALUE | asOBJ_POD | asGetTypeTraits<Floats>() | asOBJ_APP_CLASS_ALLFLOATS));
		REGISTER(engine->RegisterObjectType("Large", sizeof(Large), asOBJ_VALUE | asOBJ_POD | asGetTypeTraits<Large>() | asOBJ_APP_CLASS_ALLINTS));
		REGISTER(engine->RegisterObjectProperty("Large", "uint64 a", asOFFSET(Large, a)));
		REGISTER(engine->RegisterObjectProperty("Large", "uint64 b", asOFFSET(Large, b)));
		REGISTER(engine->RegisterObjectProperty("Large", "uint64 c", asOFFSET(Large, c)));
		REGISTER(engine->RegisterObjectType("Receiver", 0, asOBJ_REF | asOBJ_NOCOUNT));
		REGISTER(engine->RegisterObjectMethod("Receiver", "int add(int)", asMETHOD(Receiver, Add), asCALL_THISCALL));
		REGISTER(engine->RegisterObjectMethod("Receiver", "int first(int)", asFUNCTION(First), asCALL_CDECL_OBJFIRST));
		REGISTER(engine->RegisterObjectMethod("Receiver", "int last(int)", asFUNCTION(Last), asCALL_CDECL_OBJLAST));
		Receiver receiver;
		REGISTER(engine->RegisterGlobalProperty("Receiver receiver", &receiver));
		REGISTER(engine->RegisterGlobalFunction("int auxiliary(int)", asMETHOD(Receiver, Add), asCALL_THISCALL_ASGLOBAL, &receiver));
		REGISTER(engine->RegisterObjectType("Ref", 0, asOBJ_REF));
		REGISTER(engine->RegisterObjectBehaviour("Ref", asBEHAVE_ADDREF, "void f()", asMETHOD(Ref, AddRef), asCALL_THISCALL));
		REGISTER(engine->RegisterObjectBehaviour("Ref", asBEHAVE_RELEASE, "void f()", asMETHOD(Ref, Release), asCALL_THISCALL));
		REGISTER(engine->RegisterGlobalFunction("Ref@+ getRef()", asFUNCTION(GetRef), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("void takeRef(Ref@+)", asFUNCTION(TakeRef), asCALL_CDECL));
		REGISTER(engine->RegisterFuncdef("void Callback()"));
		REGISTER(engine->RegisterGlobalFunction("Callback@+ getCallback()", asFUNCTION(Callback), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("Callback@+ getNullCallback()", asFUNCTION(NullCallback), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("void hit()", asFUNCTION(Hit), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("uint takeInts(Ints)", asFUNCTION(TakeInts), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("float takeFloats(Floats)", asFUNCTION(TakeFloats), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("Ints ints()", asFUNCTION(ReturnInts), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("Floats floats()", asFUNCTION(ReturnFloats), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("Large large()", asFUNCTION(ReturnLarge), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("uint varType(const ?&in)", asFUNCTION(VarType), asCALL_CDECL));
		REGISTER(engine->RegisterGlobalFunction("double mixed(uint8,uint16,uint,uint64,float,double)", asFUNCTION(Mixed), asCALL_CDECL));

		asUINT before = jit ? jit->GetStatistics().functionsAOT : 0;
		asIScriptModule *mod = engine->GetModule("calls", asGM_ALWAYS_CREATE);
		mod->AddScriptSection("calls",
			"void callback() { hit(); }\n"
			"bool run() {\n"
			"  Large v = large();\n"
			"  Ref@ r = getRef(); takeRef(r);\n"
			"  Callback@ cb = getCallback(); cb();\n"
			"  uint n = 37;\n"
			"  return takeInts(ints()) == 41 && takeFloats(floats()) == 7 &&\n"
			"    v.a + v.b + v.c == 71 && mixed(1,2,3,4,5,6) == 21 &&\n"
			"    receiver.add(3) == 10 && receiver.first(4) == 11 &&\n"
			"    receiver.last(5) == 12 && auxiliary(6) == 13 &&\n"
			"    varType(n) == 37 && getNullCallback() is null;\n"
			"}\n");
		if( mod->Build() < 0 ) { PRINTF("%s", messages.buffer.c_str()); TEST_FAILED; }
		else
		{
			if( RequireAOT() && (!jit || jit->GetStatistics().functionsAOT - before != mod->GetFunctionCount()) ) TEST_FAILED;
			callback = mod->GetFunctionByName("callback");
			hits = 0;
			asIScriptContext *ctx = engine->CreateContext();
			CJITCall call;
			if( jit ) call.Bind(jit, ctx, mod->GetFunctionByName("run"));
			for( int entry = 0; entry < (jit ? 3 : 1); entry++ )
			{
				r = entry == 0 ? ctx->Prepare(mod->GetFunctionByName("run")) : entry == 1 ? jit->Prepare(ctx, mod->GetFunctionByName("run")) : call.Prepare();
				if( r < 0 ) TEST_FAILED;
				r = entry == 0 ? ctx->Execute() : entry == 1 ? jit->Execute(ctx) : call.Execute();
				if( r != asEXECUTION_FINISHED || !ctx->GetReturnByte() || hits != entry + 1 || reference.refs != 1 ) TEST_FAILED;
			}
			ctx->Release();
			callback = 0;
		}

		// Same bytecode and primitive ABI class, different exact object byte size.
		REGISTER(engine->RegisterObjectType("Blob", mismatch ? sizeof(WordValue) : sizeof(ByteValue), asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS | asOBJ_APP_CLASS_ALLINTS));
		REGISTER(engine->RegisterGlobalFunction("uint take(Blob)", mismatch ? asFUNCTION(TakeWord) : asFUNCTION(TakeByte), asCALL_CDECL));
		before = jit ? jit->GetStatistics().functionsAOT : 0;
		mod = engine->GetModule("size", asGM_ALWAYS_CREATE);
		mod->AddScriptSection("size", "uint probe(const Blob &in b) { return take(b); }");
		if( mod->Build() < 0 ) TEST_FAILED;
		else
		{
			if( RequireAOT() && (!jit || jit->GetStatistics().functionsAOT - before != (mismatch ? 0u : 1u)) ) TEST_FAILED;
			asIScriptContext *ctx = engine->CreateContext();
			ByteValue small = { 0x78 };
			WordValue large = { 0x12345678 };
			ctx->Prepare(mod->GetFunctionByName("probe"));
			ctx->SetArgObject(0, mismatch ? (void*)&large : (void*)&small);
			if( ctx->Execute() != asEXECUTION_FINISHED || ctx->GetReturnDWord() != (mismatch ? large.value : small.value) ) TEST_FAILED;
			ctx->Release();
		}
		if( TestExactCopies(engine, jit) ) { PRINTF("%s", messages.buffer.c_str()); TEST_FAILED; }
		engine->ShutDownAndRelease();
#undef REGISTER
	}
	fail = TestNativeCallContracts() || fail;
	return TestContextTransitions() || fail;
}
}
