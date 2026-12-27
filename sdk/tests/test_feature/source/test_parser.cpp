#include "utils.h"

namespace TestParser
{

static const char * const TESTNAME = "TestParser";

// Unfinished class
const char *script1 =
"class myclass \n"
"{             \n";

// Const with capital C
const char *script2 =
"class myclass                  \n"
"{                              \n"
"   void f(Const int&in) {}     \n"
"};                             \n";

bool Test()
{
	bool fail = false;
	int r;
	asIScriptEngine *engine;
	CBufferedOutStream bout;

	// Incomplete template types end at the buffer boundary without a '>'.
	// Exercise lookahead as well as the subsequent template type parser.
	{
		engine = asCreateScriptEngine();
		engine->SetMessageCallback(asMETHOD(CBufferedOutStream, Callback), &bout, asCALL_THISCALL);
		RegisterScriptArray(engine, true);
		const char *scripts[] = {
			"array<",
			"array<int",
			"array<array<int>",
			"array<array<array<int>>"
		};
		for (size_t n = 0; n < sizeof(scripts) / sizeof(scripts[0]); n++)
		{
			bout.buffer = "";
			asIScriptModule *mod = engine->GetModule(TESTNAME, asGM_ALWAYS_CREATE);
			mod->AddScriptSection(TESTNAME, scripts[n], strlen(scripts[n]));
			r = mod->Build();
			if (r != asERROR || bout.buffer.find("Instead found '<end of file>'") == std::string::npos)
			{
				PRINTF("Script: %s\n%s", scripts[n], bout.buffer.c_str());
				TEST_FAILED;
			}
		}

		// Complete nested types still split >> and >>> into closing brackets.
		bout.buffer = "";
		asIScriptModule *mod = engine->GetModule(TESTNAME, asGM_ALWAYS_CREATE);
		mod->AddScriptSection(TESTNAME,
			"array<array<int>> two(1);\n"
			"array<array<array<int>>> three(2);\n"
			"uint main() { return two.length() + three.length(); }\n");
		r = mod->Build();
		if (r < 0)
			TEST_FAILED;
		else
		{
			asIScriptContext *ctx = engine->CreateContext();
			r = ctx->Prepare(mod->GetFunctionByDecl("uint main()"));
			if (r < 0)
				TEST_FAILED;
			r = ctx->Execute();
			if (r != asEXECUTION_FINISHED || ctx->GetReturnDWord() != 3)
				TEST_FAILED;
			ctx->Release();
		}
		if (bout.buffer != "")
		{
			PRINTF("%s", bout.buffer.c_str());
			TEST_FAILED;
		}
		engine->ShutDownAndRelease();
	}

	// The template declaration parser must also reject EOF safely.
	{
		engine = asCreateScriptEngine();
		engine->SetMessageCallback(asMETHOD(CBufferedOutStream, Callback), &bout, asCALL_THISCALL);
		bout.buffer = "";
		r = engine->RegisterObjectType("box<class T", 0, asOBJ_REF | asOBJ_TEMPLATE);
		if (r != asINVALID_TYPE || bout.buffer.find("Instead found '<end of file>'") == std::string::npos)
		{
			PRINTF("%s", bout.buffer.c_str());
			TEST_FAILED;
		}
		engine->ShutDownAndRelease();
	}

	// Test parser errors
	{
		engine = asCreateScriptEngine(ANGELSCRIPT_VERSION);
		engine->SetMessageCallback(asMETHOD(CBufferedOutStream, Callback), &bout, asCALL_THISCALL);
		bout.buffer = "";

		asIScriptModule *mod = engine->GetModule(0, asGM_ALWAYS_CREATE);
		mod->AddScriptSection(TESTNAME, script1, strlen(script1), 0);
		r = mod->Build();
		if (r >= 0)
			TEST_FAILED;
		if (bout.buffer != "TestParser (3, 1) : Error   : Expected '}'\n"
			"TestParser (3, 1) : Error   : Instead found '<end of file>'\n")
		{
			PRINTF("%s", bout.buffer.c_str());
			TEST_FAILED;
		}

		bout.buffer = "";
		mod->AddScriptSection(TESTNAME, script2, strlen(script2), 0);
		r = mod->Build();
		if (r >= 0)
			TEST_FAILED;
		// TODO: The } token isn't unexpected, the parser is just not understanding that it is still inside the object declaration
		if (bout.buffer != "TestParser (3, 17) : Error   : Expected ')' or ','\n"
			"TestParser (3, 17) : Error   : Instead found reserved keyword 'int'\n"
			"TestParser (4, 1) : Error   : Unexpected token '}'\n")
		{
			PRINTF("%s", bout.buffer.c_str());
			TEST_FAILED;
		}

		engine->Release();
	}

	// Success
 	return fail;
}

} // namespace

