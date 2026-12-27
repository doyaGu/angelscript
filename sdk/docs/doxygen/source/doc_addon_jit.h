/**

\page doc_addon_jit JIT compiler

<b>Path:</b> /sdk/add_on/jit/

The JIT compiler translates the bytecode of the script functions to native machine
code as they are compiled or loaded, so that the application doesn't have to rely
on the interpreter of the virtual machine for the heavy lifting. It implements the
\ref doc_adv_jit "JIT compiler interface" (version 1) and generates the machine
code with the <a href="https://asmjit.com">AsmJit</a> library, which is fetched
by the CMake project of the add-on.

The add-on supports x86-64, AArch64, and 32bit x86 on Windows, Linux, macOS, and
Android. On other CPUs CJITCompiler::IsSupported() returns false and the scripts
are interpreted as usual, unless their code was \ref doc_addon_jit_aot "generated ahead of time"
as C++. All 201 bytecode instructions are handled, so the JIT
compiled functions never have to hand control back to the VM except where the VM
is needed, i.e. to raise exceptions, to suspend the execution, or when a script
function is called that couldn't be compiled.

The JIT compiler includes the internal headers of the library in order to call
registered functions and script functions directly from the native code, so it
must be compiled together with the library, or linked to a static library that
was compiled with the same options. It requires a C++20 compiler and CMake 3.24
or later for the AsmJit dependency.

\section doc_addon_jit_1 Public C++ interface

\code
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
    JIT_DIRECT_SYSTEM_CALLS    = 0x20, // call registered functions directly on all platforms (see below)
    JIT_NO_DIRECT_SYSTEM_CALLS = 0x40, // never call registered functions directly
    JIT_NO_INLINE              = 0x80, // always call the script functions instead of compiling small ones in place
    JIT_AOT_ONLY               = 0x100, // only use the code generated ahead of time, and leave the other functions to the VM
    JIT_CHECK_EVERY_STATEMENT  = 0x200  // check for suspension/line callbacks at every statement like the VM
  };

  CJITCompiler(asDWORD flags = 0);

  // Returns true if the JIT compiler can generate code for the current CPU
  static bool IsSupported();

  // asIJITCompiler
  int  CompileFunction(asIScriptFunction *function, asJITFunction *output);
  void ReleaseJITFunction(asJITFunction func);

  // Configuration (should be set before any function is compiled)
  void    SetFlags(asDWORD flags);
  asDWORD GetFlags() const;
  void    SetLogFile(FILE *file, const char *funcNameFilter = 0);
  void    SetCompileFilter(JITCompileFilterFunc_t filter, void *userParam);
  void    SetNativeCallDepth(asUINT depth);
  void    SetBailInstructions(const asEBCInstr *instructions, asUINT count);
  void    SetMaxFunctionSize(asUINT sizeInDWords);
  void    SetMaxInlineSize(asUINT sizeInDWords);
  int     SetCompileThresholds(asUINT calls, asUINT iterations);
  int     CompileDeferred(asIScriptModule *module);
  void    SetProfileThreshold(asUINT calls);
  int     AddIndexer(const asSFuncPtr &method, const SJITIndexer &indexer);
  enum    ELengthQuery { JIT_QUERY_LENGTH, JIT_QUERY_IS_EMPTY };
  int     AddLengthQuery(const asSFuncPtr &method, const SJITIndexer &container, ELengthQuery query);

  // Ahead of time compilation
  void SetAOTOutput(const char *directory);
  int  WriteAOTOutput();
  int  AddAOTFunctions(const SJITAOTFunction *functions, asUINT count);

  SJITStatistics GetStatistics() const;

  // Faster versions of the methods of the context for calling script functions
  int Prepare(asIScriptContext *ctx, asIScriptFunction *func);
  int Execute(asIScriptContext *ctx);

  // Memory functions for the engine that are faster for the small objects of the scripts
  static void *AllocMemory(size_t size);
  static void  FreeMemory(void *mem);
};

// Where a container keeps its elements, see CJITCompiler::AddIndexer and AddLengthQuery
struct SJITIndexer
{
  int bufferOffset; // offset in the object of the pointer to the buffer, which may be null
  int lengthOffset; // offset in the buffer of the number of elements, an asUINT
  int dataOffset;   // offset in the buffer of the first element
};

// Adds the indexers and length queries of the array add-on to the compiler (in jit_scriptarray.cpp)
int JIT_AddScriptArrayIndexers(CJITCompiler *jit);
\endcode

\section doc_addon_jit_2 Usage

The JIT compiler is attached to the engine before any script is compiled. The engine
must also be told to include the JIT instructions in the bytecode, otherwise there
are no entry points for the native code. The compiler object must outlive the engine
since the engine calls it to release the native code when the functions are destroyed.

\code
CJITCompiler *jit = new CJITCompiler();
asIScriptEngine *engine = asCreateScriptEngine();
engine->SetEngineProperty(asEP_INCLUDE_JIT_INSTRUCTIONS, true);
engine->SetJITCompiler(jit);

... compile and execute scripts as usual ...

engine->ShutDownAndRelease();
delete jit;
\endcode

Nothing else changes for the application. Exceptions, line callbacks, suspension,
debugging with \ref asIScriptContext::GetAddressOfVar "GetAddressOfVar", saving
and loading of bytecode, etc all work the same way as with the interpreter. The
observable differences are that the bytecode contains the JIT instructions, so
for example the positions reported by \ref asIScriptFunction::GetLineEntry
"GetLineEntry" are not the same as without them, and that the AddRef and Release
behaviours are called less often, as the references that the VM adds and
releases again right after are left out.

The generated code calls registered functions directly with their native calling
convention whenever the signature allows it (primitives, references, and handles
as arguments; primitives, references, handles, or value types as return value,
except the value types that the compilers for 32bit x86 other than MSVC return
in memory),
instead of going through the code the VM uses, which marshals the arguments for
the calling convention at runtime. The 32bit integer, float, and double arguments
that are pushed for the call are passed from the registers that hold them, also
past the instructions computing the other arguments, so that the call doesn't
wait for them to be stored on the script stack and loaded again. The floats and
doubles held in vector registers are passed and copied in them. The floats and
doubles that the functions return are copied to the variables from the vector
registers they are returned in, and the variables that they are copied on to are
held in vector registers too, so that a value that goes from one call to the next
doesn't go through a general purpose register. On an Apple M5 a loop that adds to
a variable with a registered int function takes 1.4 nanoseconds per call instead
of 2.5, one that adds to a float with a registered function 1.1 instead of 4.2, and
one that calls a math function on a double 7.6 instead of 14.8. The square roots, absolute values, and roundings down and up of the C library
(sqrt, fabs, floor, and ceil, and their float versions sqrtf and so on), registered
by the application like the \ref doc_addon_math "math add-on" does, aren't called
at all but computed by the instructions of the CPU, whatever their names in the
scripts. On x86 the roundings need SSE4.1, without which the functions are called.
A loop that adds the square roots of floats takes 0.6 nanoseconds per iteration
instead of 1.45. The code generated ahead of time calls them. Like the registered
functions, the AddRef and Release behaviours of reference types are called
directly when handles are copied or objects are freed.
The handles copied from the temporary variables that are released right after,
for example the result of p.next in @p = p.next, are moved instead, so no
reference is added and released for them. On x86 and AArch64 the generated code
counts the references of the script classes itself like the engine does, and only
calls their AddRef and Release when an object loses its last reference or is
resurrected while it is being destroyed. The casts of handles add the reference to
an object in place too, after comparing its class with those of the module that
derive from the class cast to or implement the interface, up to four, which are
looked up when the function is compiled. For the casts of the objects of other
classes, and in the code generated ahead of time, the ids of the types are compared
instead of looking up the type of the id in the engine, which takes a lock. A cast from a local variable that isn't used again before the variable that
holds the result is released lends the reference of the variable cast from instead
of adding one, as long as nothing in between calls anything but the methods compiled
in place that neither call nor release anything. The result gets a reference of its
own only where the VM may see it, at a suspension, an exception, or a return to the
VM. On an Apple M5 that takes a loop casting a handle of an interface to the class
of its object from 10.1 to 1.4 nanoseconds per iteration, and so does a loop casting
it to a base class or another interface, which took about 10.5. The default assignment of a script
class without a destructor, garbage collection, or members other than primitives and
enums copies the bytes of the members in place when both objects are of the class of
the variable assigned to, instead of the engine's assignment looking at each member.
On an Apple M5 that takes a loop adding script-class 2D vectors from 61 to 51
nanoseconds per iteration. The code generated ahead of time still calls the
assignment.

The objects of those plain script classes that a function creates and that never
leave it, like the temporary results of the operators of a vector class, aren't
allocated by the JIT compiled code either. A variable of the function qualifies
when its objects are created by asBC_ALLOC or by functions compiled in place that
return a new object, and are only used to read and write their members, to check
them for null, to be released, and to be passed to the default assignment and to
the methods compiled in place that use them the same way. The objects of such
variables are kept in memory that the context holds for the functions at each
depth of its call stack, as only one function executes at a depth at a time, and
that it releases with the context. Their header has a reference more than that of
an allocated object, so the VM can go on with them after an exception or a
suspension like with any other object without ever freeing them, and the compiled
code only forgets them where they are released. Only the reference count and the
flags beside it are written where an object is created, as the VM may have changed
them, and the rest of the header when the function is entered. The members are read
and written in memory. On an Apple M5 the loop adding
script-class 2D vectors takes 21 nanoseconds per iteration instead of 51, and
RetObj.1 of the test_performance project 0.075 seconds instead of 0.121. The code
generated ahead of time allocates the objects. The initialization lists that hold only
primitives, enums, or value types without a destructor are freed without going
through their elements. A C++ exception thrown by a function called this way is
still caught and turned into a script exception like with the VM. For that the
exception must be able to pass through the generated code, which needs unwind
information for it. The add-on registers the unwind information on x86-64 and
ARM64 Windows; x86-64 Linux, FreeBSD, NetBSD, OpenBSD, and DragonFly; AArch64
Linux, FreeBSD, NetBSD, OpenBSD, and macOS, including arm64e; and 32bit MinGW
with the DWARF unwinder. The runtime handler chains used by 32bit MSVC and by
32bit MinGW with SJLJ or SEH need no unwind table for the generated frames.
On other platforms, notably x86-64 macOS, the direct calls are only made when
the library is compiled with AS_NO_EXCEPTIONS, or when the
\ref CJITCompiler::JIT_DIRECT_SYSTEM_CALLS flag is set, in which case a C++
exception thrown by a registered function that was called directly terminates the
application.
\ref CJITCompiler::JIT_NO_DIRECT_SYSTEM_CALLS turns the direct calls off. Neither
flag applies to the code generated ahead of time, see \ref doc_addon_jit_aot.

The constructors that only set members to their arguments and to constants, like
the default constructors, the initializations of the members, and the constructors
of vector classes taking the coordinates, are compiled in place of asBC_ALLOC for
the script classes without garbage collection, whose objects are created in the
frame or allocated. The VM executes the instruction, which calls the constructor,
where it has something to do, like calling the line callback, or where the call
would grow the call stack or need another stack block. The other constructors are
called. On an Apple M5 that takes the loop adding script-class 2D vectors from 21
to 12 nanoseconds per iteration, and RetObj.1 and RetObj.2 of the test_performance
project about 11% less time. The code generated ahead of time calls the
constructors.

The application can call the script functions through \ref CJITCompiler::Prepare
and \ref CJITCompiler::Execute instead of the methods of the context with the same
names. They have the same effects, but Execute enters the native code of the
function directly instead of through the VM, and Prepare only resets what the
previous execution has changed. This makes the calls of short script functions
from the application about twice as fast. The arguments and the return value
are set and read with the methods of the context as usual, and the methods of the
compiler and of the context can be mixed. Execute leaves the execution to the
context if the engine uses another JIT compiler, if the function isn't compiled,
or if a line callback is set.

\code
jit->Prepare(ctx, func);
ctx->SetArgDWord(0, 42);
if( jit->Execute(ctx) == asEXECUTION_FINISHED )
  result = ctx->GetReturnDWord();
\endcode

A function that the application calls many times with the same context can be
bound to it with \ref CJITCall, whose Prepare and Execute do what the methods of
the compiler check and look up at every call once, when the call is bound, which
makes the calls about twice as fast again. They have the same effects, fall back
to the methods of the compiler whenever the context isn't where the last call of
the function left it, and can be mixed with the methods of the compiler and of
the context. The call must be used by the thread that bound it.

\code
CJITCall call;
call.Bind(jit, ctx, func);
for( int n = 0; n < count; n++ )
{
  call.Prepare();
  ctx->SetArgDWord(0, n);
  if( call.Execute() == asEXECUTION_FINISHED )
    sum += ctx->GetReturnDWord();
}
\endcode

The objects of the script classes without a destructor, garbage collection, and
members other than primitives and enums are freed directly when they lose their
last reference, instead of through the generic destruction of the engine, which
looks at every member. Single threaded applications gain from building the
library with AS_NO_THREADS as well, which makes the reference counts plain
integers and takes the locks out of the garbage collector: on an Apple M5 a
small script object then costs about 13% less to create and destroy, and one
known to the garbage collector about a third less.

When \ref asEP_AUTO_GARBAGE_COLLECT is set, which is the default, every execution
ends with a step of the garbage collector if it knows any objects, which takes
longer than the call of a short script function itself. Applications that call
script functions often should turn the property off and call
\ref asIScriptEngine::GarbageCollect themselves at a convenient time, e.g. once
per frame.

The engine allocates the script objects, the arrays, and much of its other memory
in small blocks that are freed again soon after. \ref CJITCompiler::AllocMemory
and \ref CJITCompiler::FreeMemory are memory functions for the engine that keep the
freed blocks of up to 1 KB for reuse, which makes the scripts that create many
objects about a third faster with the JIT compiler, and 10 to 20% faster with the
interpreter. Each thread keeps the blocks it frees in lists of its own, so that
most allocations take no lock. The memory of the blocks is never returned to the
system. The functions must be set before the first engine is created, and must
not be changed while memory allocated with them is still in use. They can be used
without attaching the JIT compiler to the engine too.

\code
asSetGlobalMemoryFunctions(CJITCompiler::AllocMemory, CJITCompiler::FreeMemory);
\endcode

The strings of the \ref doc_addon_std_string "string add-on" are allocated by
std::string, which takes the memory from operator new instead. Applications that
execute the scripts in a single thread only can also compile the library with
AS_NO_THREADS, which makes the reference counts of the objects plain integers
instead of atomic ones, and takes the locks out of the memory functions.

Note that the JIT functions are compiled when the module is built by default, so
the build takes longer. For scripts that are compiled often but run rarely the
functions can be compiled only once they are executed often enough, see
\ref doc_addon_jit_tiered, and a \ref CJITCompiler::SetCompileFilter "compile filter"
can leave the functions that don't matter to the VM.

\section doc_addon_jit_tiered Tiered compilation

Most scripts spend nearly all of their time in a small part of their functions,
and compiling the others only makes the build slower and takes memory. With
\ref CJITCompiler::SetCompileThresholds "SetCompileThresholds" the compiler leaves
the functions to the VM at first, as HotSpot and LuaJIT leave them to their
interpreters, and compiles each function when it has been called the given number
of times, or when one of its loops has run the given number of iterations.

\code
CJITCompiler *jit = new CJITCompiler();
jit->SetCompileThresholds(1000, 1000);
engine->SetJITCompiler(jit);
\endcode

A function that is compiled in a loop goes on with the loop in the compiled code,
so that a function that loops for a long time, e.g. the main function of a script,
doesn't have to be called again to run natively. The iterations are counted for
each loop across the calls of the function, and a threshold of 0 iterations
doesn't count them. A threshold of 0 calls compiles all functions when the module
is built, which is the default. The thresholds are limited to 16383, and must be
set before any function is compiled, otherwise SetCompileThresholds fails. The
engine must use the CJITCompiler itself, not a compiler that forwards to it, as
the deferred functions call back into it.

Until a function is compiled the VM calls into the compiler to count at the
JitEntry instruction of its first statement and at the first one of each loop,
and the compiled code calls the function through the VM. Once it is compiled,
the compiled code calls it natively. The calls through \ref CJITCompiler::Execute
count as well. The thread that reaches a threshold compiles the function and
continues with its compiled code, while other threads that execute the function
at the same time go on in the VM. A function that can't be compiled stays with
the VM for good. The short functions
are compiled in place in the compiled functions that call them whether they are
compiled themselves or not, and the functions whose code was generated ahead of
time use it right away. In the \ref SJITStatistics "statistics" functionsDeferred
counts the functions whose compilation was deferred, and functionsCompiled the
ones compiled so far, including those compiled when the module was built.
Everything else behaves as with the functions compiled up front: the exceptions,
line callbacks, suspension, saving the bytecode, and the rest work as with the
interpreter.

The functions that haven't reached their thresholds can be compiled in the
background with \ref CJITCompiler::CompileDeferred "CompileDeferred", called from a
thread of the application while the scripts run, so that neither the build nor
the first calls of the functions wait for the compiler. The calls go on in the VM
until the code of a function is installed, and continue in it like when a
threshold is reached. The module must not be built again or discarded until the
call returns. Compiling takes about 24 microseconds per function on an Apple M5
Pro, 1 microsecond per bytecode instruction, three times as long as the engine
takes to compile the function.

\code
jit->SetCompileThresholds(1000, 1000);
mod->Build();
std::thread([jit, mod]() { jit->CompileDeferred(mod); }).detach();
\endcode

With the thresholds 2,3 the feature tests of the library compile 636 of their
8756 functions, 11788 instead of 146548 bytecode instructions. The tests of the
test_performance project compile 590 of their 970 functions with the thresholds
2,3, and 330 with 1000,1000. With the thresholds 2,3 the tests take as long as
when all functions are compiled up front, as the functions that run long enough
to matter spend so little of their time in the VM. With 1000,1000 they take 3%
longer by the geometric mean, as the shortest tests spend a larger part of their
time in the VM.

\section doc_addon_jit_profiles Profiles

The virtual and interface methods are compiled in place of their calls if the only
class of the module that implements them, or all the classes that inherit a virtual
method, have the same implementation, see \ref doc_addon_jit_4. Where several classes
of the module implement a method differently, the bytecode doesn't tell which of
them the objects at a call are of, but most calls only ever see objects of one class,
which is what HotSpot builds on too, and few see more than two or three. Such calls
note the classes of their objects, up to three, in a profile of the compiled code if
one of the implementations is small enough to be compiled in place, and the compiled
code counts down their calls. When they have been made the number of times set with
\ref CJITCompiler::SetProfileThreshold "SetProfileThreshold", 10000 by default, the
function is compiled again if a call has seen a class since the code was compiled,
with the methods of the classes seen compiled in place of the call, each after a
check of the class of the object, and once for the classes that share an
implementation. The calls are counted again otherwise, and a threshold of 0 doesn't
note the classes.

\code
jit->SetProfileThreshold(1000);
\endcode

The objects of other classes call the method as usual. The calls that haven't seen
an object yet, e.g. those of a later loop, go on noting their classes in the new
code, so that the function can be compiled again for them, 3 times at most. The calls
compiled in place note the objects of other classes too, which are compiled in place
as well if the function is compiled again. Only the classes of the module of the function are
compared with, as the other modules and their classes may be discarded while the
function still exists. The thread whose call has counted down compiles the function
again, leaves that call to the VM, and goes on in the new code after it, as do the
next calls of the function, while the calls under way in other threads finish in the
old code. The old code is kept until the function is released. In the
\ref SJITStatistics "statistics" functionsRecompiled counts the functions compiled
again. The functions deferred by the \ref doc_addon_jit_tiered "tiered compilation"
note the classes once they are compiled, not while the VM executes them.

Calling a method that 2 classes override 10 million times in two loops, each with
the objects of one class, took 0.011 seconds instead of 0.025 with the profiles, and
calling an interface method of 2 classes the same way 0.009 seconds instead of 0.027.
The function is compiled 3 times in each, once more for the second loop. Calling an
interface method on the objects of 3 classes in turn 12 million times took 0.084
seconds instead of 0.19 on an Apple M5 Pro once the function was compiled again with
the three methods in place, the same as with the objects of one class. None of the
other tests of the test_performance project make such calls, so their times don't
change, and with the threshold 2 the feature tests of the library compile 6 of their
8820 functions again.

The calls through function pointers are compiled in place the same way for the
script functions that the pointer may hold: right away for those named by the
function-pointer literals of the calling function, and for those that the call has
seen once the function is compiled again. The code compares the pointer with each of
them, and calls any other function, delegate, or null pointer as usual, noting the
functions that it sees and counting down. The calls that know no function note those
they see if a function of the module with the signature of the funcdef is small
enough to be compiled in place. The functions compiled in place are kept alive as
long as the code that compares with them. Calling a function 20 million times
through a local function pointer set to it took 1.42 nanoseconds per call instead of
2.9 on an Apple M5 Pro, the same as calling it directly, and through a function
pointer parameter that is set to one of two functions in turn 1.39 nanoseconds
instead of 4.2.

\section doc_addon_jit_indexers Indexers

The scripts index the arrays and the other containers through methods that are
registered with the engine, so each access is a call of a registered function, even
though the method does little more than check the index and compute the address of
the element. \ref CJITCompiler::AddIndexer "AddIndexer" tells the compiler how such a
container keeps its elements, so that the compiled code finds the element itself
where the method is called. The object must point to a buffer, which holds the
number of elements as an asUINT and then the elements one after the other, and the
methods must be registered as \ref asCALL_THISCALL "thiscall" methods of a template
type with a single subtype, take one uint by value, and return a reference to the
element. The elements are of the size of the subtype, and the objects that aren't
handles are stored as pointers to them, as the array add-on does. The methods are
found by their native function, so the method given must be the same as the one
registered, and the methods registered through a wrapper, or by other types, are
called as usual. They must be added before any function is compiled.

\code
SJITIndexer indexer = { offsetof(CMyArray, buffer), offsetof(SMyBuffer, length), offsetof(SMyBuffer, data) };
jit->AddIndexer(asMETHODPR(CMyArray, At, (asUINT), void*), indexer);
\endcode

The compiled code calls the method where the pointer to the buffer is null or the
index is out of range, which sets the script exception as usual. The file
jit_scriptarray.cpp of the add-on has JIT_AddScriptArrayIndexers, which adds the
At methods of the \ref doc_addon_array "array add-on", whose opIndex they implement,
with the layout of its buffer found by creating some arrays in an engine of its own.
It must be compiled together with the array add-on. The code generated ahead of
time finds the elements the same way. The indexers are part of the key of that
code, so the application must add the same ones when it generates the code and
when it uses it, otherwise the functions that call them don't find their code.

\code
CJITCompiler *jit = new CJITCompiler();
JIT_AddScriptArrayIndexers(jit);
engine->SetJITCompiler(jit);
\endcode

With the indexers of the arrays, ClassProp of the test_performance project takes
0.011 seconds instead of 0.021, Array.2 0.012 instead of 0.028, and Array.1 0.061
instead of 0.070. With the code generated ahead of time ClassProp takes 0.010
seconds instead of 0.021, Array.2 0.010 instead of 0.030, and Array.1 0.065
instead of 0.075.

The methods that only return the number of elements, like length, are calls of
registered functions too, often in the condition of a loop over the elements.
\ref CJITCompiler::AddLengthQuery "AddLengthQuery" adds a method that returns the
number of elements as a uint, or whether there are none as a bool, for a container
with the same layout, of which only the offsets of the buffer and of the number of
elements are used. The methods must be registered as thiscall methods that take
nothing. The compiled code calls the method where the pointer to the buffer is null,
and the null objects raise the exception as usual. JIT_AddScriptArrayIndexers adds
the length and isEmpty methods of the arrays as well, and the code generated ahead of
time reads the number of elements the same way. The length queries are part of the
key of that code like the indexers.

\code
jit->AddLengthQuery(asMETHOD(CMyArray, GetSize), indexer, CJITCompiler::JIT_QUERY_LENGTH);
jit->AddLengthQuery(asMETHOD(CMyArray, IsEmpty), indexer, CJITCompiler::JIT_QUERY_IS_EMPTY);
\endcode

On an Apple M5, a loop that calls a method of each object in an array of 100 handles,
with the length of the array in its condition, takes 4.4 nanoseconds per object
instead of 6.0 with the length method of the arrays added.

\section doc_addon_jit_suspend Suspension and line callbacks

The VM checks at every statement whether the execution is to be suspended or a
line callback is to be called. The JIT compiled code only checks where such a request
may have come since the last check: when the function is entered, after the calls of
registered and script functions, which may call \ref asIScriptContext::Suspend "Suspend",
\ref asIScriptContext::Abort "Abort", or \ref asIScriptContext::SetLineCallback "SetLineCallback",
and once in each iteration of a loop. The code goes on in the VM where it finds a
request, and the VM suspends the execution at the next statement or calls the line
callback for it, so the requests of the functions called are answered at the same
statement as with the VM. Those of other threads, e.g. of a watchdog that aborts the
scripts that run too long, are answered by the next iteration of a loop, call, or
return at the latest.

While a line callback is set, the functions that the VM enters, including the one it
goes on in when it reaches the next entry point of its compiled code, are compiled
again with the checks at every statement, and keep that code, also when they are
compiled again with the \ref doc_addon_jit_profiles "profiles". The deferred functions
of the \ref doc_addon_jit_tiered "tiered compilation" that are compiled while a line
callback is set are compiled with the checks right away. So once a debugger has set a
line callback the functions it has seen check at every statement, and the others
don't. Applications that always set a line callback, e.g. to time out the scripts,
can set the flag \ref CJITCompiler::JIT_CHECK_EVERY_STATEMENT, with which all the
functions check at every statement from the start, so that they are only compiled
once. In the \ref SJITStatistics "statistics" functionsForLineCallbacks counts the
functions compiled again for the line callbacks.

Leaving out the other checks makes the tests of the test_performance project 1.13
times as fast by the geometric mean as with the checks at every statement, which is
nearly the 1.15 times that \ref CJITCompiler::JIT_NO_SUSPEND gains by leaving out
all of them. Assign.1 for example takes 0.002 seconds instead of 0.007, and Call
0.113 instead of 0.127. The feature tests of the library compile 52 of their 8756
functions again for the line callbacks.

\section doc_addon_jit_aot Ahead of time compilation

Where the application may not generate machine code at run time, for example on
iOS and the game consoles, or on the CPUs that the JIT compiler doesn't support,
the add-on can generate C++ code for the script functions instead, which is then
compiled into the application. The code is generated by running the application
with an output directory set with \ref CJITCompiler::SetAOTOutput "SetAOTOutput",
so that the compiler generates the C++ code for each function it is given, and
\ref CJITCompiler::WriteAOTOutput "WriteAOTOutput" writes it to the directory.

\code
jit->SetAOTOutput("path/to/aot");
... build or load the scripts ...
if( jit->WriteAOTOutput() < 0 )
  ... report the error ...
\endcode

The directory then holds the files jit_aot_NNN.cpp with up to 256 functions each,
and jit_aot_functions.cpp with the table of the functions, g_jitAOTFunctions. Only
the files that have changed are written, and the ones left over from a previous
run with more functions are removed, so that the next build of the application only
compiles what has changed. The CMake option AS_JIT_AOT_DIR of the add-on names the
directory to build the files from, and defines AS_JIT_AOT_TABLE, with which jit.h
declares the table. The application adds the functions to the compiler before any
script is compiled:

\code
#ifdef AS_JIT_AOT_TABLE
jit->AddAOTFunctions(g_jitAOTFunctions, g_jitAOTFunctionCount);
#endif
\endcode

The code of a function is found by a key computed from its bytecode. The key leaves
out the addresses of the functions, types, and global variables, and the ids of the
functions and types, which the generated code reads from the bytecode as it runs.
This way the code generated by one execution of the application works in any other
that compiles the same scripts or loads their saved bytecode, with any number of
engines, and all functions with the same bytecode share the same code. The key also
includes the version of the library and the size of the pointers. The functions
that no code was generated for, e.g. because the script was changed after the code
was generated, are compiled by the JIT compiler as usual, or left to the VM if the
CPU isn't supported or the \ref CJITCompiler::JIT_AOT_ONLY flag is set. Should the
code of two different functions get the same key, which is very unlikely with 128
bits, neither is written and a warning is sent to the message callback.

The generated functions call each other and the JIT compiled functions natively,
and are called natively by them. Like the JIT compiled functions they call the
registered functions directly, count the references of the script classes
themselves, move the handles out of the temporary variables, free the plain
initialization lists without going through their elements, create the objects of
the script classes without the VM, and find the elements of the
\ref doc_addon_jit_indexers "indexers" themselves. They make the direct calls on every
platform whose calling convention they know, regardless of the flags for the
direct system calls, as the C++ compiler provides the unwind information for them
and they catch the C++ exceptions themselves where they are entered from the VM or
the application. Exceptions, suspension, line callbacks, and the rest work the
same way as with the JIT compiled functions. Like the add-on, the generated code
includes the internal headers of the library, so it must be compiled with the
same options as the library.

As the direct calls depend on the calling convention, the code must be generated
by a build of the application for the same pointer size and calling convention
as the build it is compiled into, e.g. by any 64bit ARM build for iOS. Each file
checks the macros of as_config.h for this, and doesn't compile otherwise. The
direct calls are made on x86-64, 64bit ARM, and 32bit x86. On the other CPUs, on
big endian ones, and with AS_MAX_PORTABILITY the generated code makes none.

\section doc_addon_jit_perf Performance

The table shows the time in seconds for the tests in the test_performance project
when run with the interpreter, with the JIT compiler without direct system calls
(\ref CJITCompiler::JIT_NO_DIRECT_SYSTEM_CALLS), with the JIT compiler with the
default settings, with the JIT compiler and the pooled memory functions, and with
the code generated ahead of time without them. Measured on an Intel Core i9-14900K
with the 64bit release build from Visual Studio 2022, as the median of three runs.
With the JIT compiler and ahead of time the tests Call and Call2 call the script
functions through \ref CJITCompiler::Prepare and \ref CJITCompiler::Execute. Calls
between script functions are made natively, which is what speeds up Fib, and the
methods that Intf and Mthd call are compiled in place. The function that RetObj.3
calls is compiled in place too, and borrows the reference of the handle that it
gets. RetObj.1, RetObj.2, and Array.1 spend much of their time allocating the
objects they create, which the pooled memory functions speed up.

<pre>
Test           VM       No direct  JIT      JIT+pool  AOT
Basic          0.246    0.082      0.026    0.026     0.045
Basic2         0.085    0.005      0.005    0.005     0.009
Call           0.272    0.114      0.113    0.116     0.117
Call2          0.378    0.178      0.180    0.179     0.176
Fib            0.349    0.086      0.085    0.088     0.095
Int            0.053    0.018      0.006    0.006     0.009
Intf           0.126    0.005      0.005    0.005     0.028
Mthd           0.124    0.005      0.005    0.005     0.022
String         0.231    0.198      0.125    0.126     0.137
String2        0.154    0.100      0.057    0.058     0.075
StringPooled   0.152    0.115      0.040    0.040     0.052
ThisProp       0.191    0.017      0.017    0.017     0.022
Vector3        0.090    0.065      0.013    0.013     0.013
Assign.1       0.111    0.002      0.002    0.002     0.009
Assign.2       0.199    0.004      0.004    0.004     0.012
Assign.3       0.164    0.008      0.008    0.008     0.014
Assign.4       0.264    0.014      0.014    0.014     0.019
Assign.5       0.281    0.014      0.014    0.014     0.019
Array.1        0.468    0.149      0.106    0.068     0.119
Array.2        0.182    0.077      0.036    0.036     0.049
GlobalVar      0.109    0.034      0.016    0.016     0.017
ClassProp      0.172    0.042      0.020    0.020     0.026
RetObj.1       0.606    0.226      0.226    0.138     0.242
RetObj.2       0.365    0.110      0.110    0.067     0.146
RetObj.3       0.106    0.002      0.002    0.002     0.027
</pre>

By the geometric mean of the speedups over the interpreter, the tests are 8.8
times as fast with the JIT compiler, 9.2 times with the pooled memory functions
too, and 5.2 times with the code generated ahead of time. Nearly half of the
difference between the JIT compiled code and the generated code is in Intf, Mthd,
and RetObj.3, whose calls the JIT compiler compiles in place. The time the
interpreter takes depends on where its code ends up in the executable, which is
why it was measured with the build of the test without the generated code. In the
build with the generated code the interpreter took 6.5 instead of 5.5 seconds for
all the tests.

The 32bit x86 build gains as much or more, as the interpreter is slower there.
RetObj.1 for example takes 0.704 seconds with the interpreter, and 0.160 seconds
with the JIT compiler and the pooled memory functions. 64bit integer operations
are done by helper functions on 32bit hosts.

The table below shows the same tests measured on an Apple M5 Pro with the arm64
release build from Apple clang 21 on macOS, as the fastest of the ten runs of each
test in six runs of the program. By the geometric mean of the speedups over the
interpreter, the tests are 3.9 times as fast with the JIT compiler without direct
system calls, 5.4 times with the default settings, 5.7 times with the pooled memory
functions too, and 4.2 times with the code generated ahead of time. The JIT
compiler gains less than on x86-64, as the interpreter is faster on this CPU.

<pre>
Test           VM       No direct  JIT      JIT+pool  AOT
Basic          0.153    0.067      0.027    0.026     0.039
Basic2         0.048    0.006      0.006    0.006     0.014
Call           0.165    0.083      0.080    0.082     0.082
Call2          0.206    0.114      0.115    0.116     0.114
Fib            0.279    0.075      0.074    0.074     0.089
Int            0.044    0.020      0.006    0.006     0.007
Intf           0.097    0.009      0.009    0.010     0.028
Mthd           0.093    0.009      0.009    0.009     0.023
String         0.188    0.153      0.070    0.070     0.081
String2        0.106    0.083      0.036    0.036     0.055
StringPooled   0.131    0.121      0.046    0.045     0.050
ThisProp       0.097    0.008      0.008    0.008     0.006
Vector3        0.081    0.067      0.008    0.008     0.008
Assign.1       0.050    0.005      0.005    0.005     0.011
Assign.2       0.087    0.010      0.010    0.010     0.010
Assign.3       0.078    0.012      0.012    0.012     0.008
Assign.4       0.084    0.015      0.016    0.016     0.012
Assign.5       0.085    0.015      0.016    0.015     0.012
Array.1        0.176    0.080      0.060    0.041     0.063
Array.2        0.085    0.009      0.009    0.009     0.009
GlobalVar      0.039    0.034      0.012    0.013     0.018
ClassProp      0.068    0.009      0.009    0.009     0.009
RetObj.1       0.218    0.055      0.056    0.044     0.129
RetObj.2       0.128    0.043      0.043    0.027     0.067
RetObj.3       0.040    0.003      0.003    0.003     0.009
</pre>

The test_jit_bench project in /sdk/tests/test_jit_bench measures smaller loops
written like the scripts of applications, which use what the tests of
test_performance don't, e.g. the calls of registered functions taking and returning
floats, the generic calling convention, the methods called on the elements of
arrays, script-class vectors, the casts to base classes and interfaces, and the
calls through function pointers. It prints the nanoseconds per iteration with the
VM and with the JIT compiler, and fails if their results differ.
Some of its tests on the Apple M5 Pro, in nanoseconds per iteration, the fastest of
three runs in two runs of the program:

<pre>
Test             VM       JIT      Speedup
intArraySum      14.36    0.79     18.2
floatArrayDot    18.94    3.17     6.0
doubleMath       18.96    7.62     2.5
sqrtSum          13.77    0.61     22.6
switchOps        13.25    0.64     20.7
funcdefCalls     10.08    1.41     7.1
directCalls      10.04    1.41     7.1
callbackCalls2   15.10    1.41     10.7
shapes           40.12    2.15     18.7
globals          4.82     0.48     10.0
memberArray      16.03    1.31     12.2
int64Math        5.98     0.97     6.2
castIntf         17.66    1.42     12.4
stringOps        80.42    8.52     9.4
dictionaryOps    31.86    9.56     3.3
vec2Test         170.69   8.02     21.3
nativeTest       14.04    1.13     12.4
genericTest      18.30    5.56     3.3
arrayTest        33.45    2.16     15.5
stringTest       272.26   107.67   2.5
</pre>

The loops on strings and dictionaries spend most of their time in the add-ons,
doubleMath waits for each result in turn, and the generic function reads its
arguments through the interface.

\section doc_addon_jit_limits Known limitations

 - Imported functions, and the delegates of interface methods and of registered
   functions, are called through a helper function that uses the call stack of the
   VM, so these calls are not faster than with the interpreter. The delegates of
   the other script methods are called natively by the JIT compiled functions, but
   not by the code generated ahead of time.
 - The generated frames have no unwind information on x86-64 macOS and on
   platforms outside the matrix above. A C++ exception that passes through them
   terminates the application, which is why direct system calls are opt-in there
   unless the library is built with AS_NO_EXCEPTIONS.
 - The code generated ahead of time does not compile callees in place, which can
   make calls of short script functions slower than with the JIT compiler. It
   creates the objects of registered types through a helper function, keeps the
   variables in memory on big endian CPUs, checks for suspension and line
   callbacks at every statement, and on AArch64 calls functions that return a
   value type in memory through the engine, as the generated C++ can't pass the
   hidden pointer in x8.
 - Direct system calls are only made for functions with primitive, reference,
   and handle parameters, and primitive, reference, handle, and value type return
   values. Everything else goes through the same code as the VM, except that the
   functions with asCALL_GENERIC, other than the variadic ones, get an
   asIScriptGeneric that knows where their arguments are and which types they
   have, instead of looking them up for each argument read and value returned.
   Those whose arguments aren't released after the call and whose returned
   handle doesn't get a reference are called directly with that interface on the
   native stack, which takes a loop calling a registered generic function on a
   float from 8.1 to 6.2 nanoseconds per call on an Apple M5. The rest of the time
   is spent in the function reading its arguments through the interface.
 - The \ref doc_addon_jit_tiered "deferred functions" are compiled by the thread
   that executes them when they reach a threshold, which waits for the compilation.
   The application can call \c CJITCompiler::CompileDeferred from another thread
   before then; recompilation with the
   \ref doc_addon_jit_profiles "profiles" is still synchronous.
 - The profiles note up to three classes at a call. The objects of further classes
   call the methods.
 - The objects that a function keeps in its frame, see the
   \ref doc_addon_jit_2 "usage", are only valid while it runs, as the functions
   called later at the same depth of the call stack reuse the memory. An application
   that keeps one of them through the context, e.g. a debugger that adds a reference
   to an object that \c asIScriptContext::GetAddressOfVar returns, holds an object
   that is gone once the function has returned. With
   \ref CJITCompiler::JIT_NO_INLINE, or \ref CJITCompiler::SetMaxInlineSize set to 0,
   the objects are always allocated.
 - Only x86-64, AArch64, and 32bit x86 are supported, as those are the
   architectures supported by AsmJit's UniCompiler.
 - The deprecated asBC_STR instruction is executed by the VM.

\subsection doc_addon_jit_remaining Remaining work

There are no TODO or FIXME markers left in the add-on source. The remaining
engineering work is:

 - Add native automated exception-unwinding coverage for Windows ARM64, macOS
   arm64e, the BSDs, and the DWARF, SJLJ, and SEH variants of 32bit MinGW. The
   implementations need runtime validation against their native unwinders.
 - Find an unwind-registration scheme that works with the system unwinder on
   x86-64 macOS, so that direct system calls can be enabled there by default.
 - Extend direct system calls to more native ABI layouts. Complex value types
   continue to be called through the interfaces of the engine today, and so do
   the asCALL_GENERIC functions whose arguments are released after the call or
   whose returned handle gets a reference.
 - Avoid synchronous compilation pauses at tier and profile thresholds. The
   application can already compile not-yet-triggered deferred functions in a
   worker thread with \c CJITCompiler::CompileDeferred, but the add-on has no
   scheduler of its own.
 - Add runtime JIT backends for further architectures when AsmJit's UniCompiler
   provides the required support. AOT remains the portable fallback.

\section doc_addon_jit_3 Debugging aids

Should a script behave differently with the JIT compiler the flags can be used to
narrow down the problem. \ref CJITCompiler::JIT_NO_REGISTER_CACHE turns off the
register allocation for the local variables, \ref CJITCompiler::JIT_NO_INLINE turns
off the inlining, \ref CJITCompiler::JIT_SYNC_EVERY_INSTR
makes the native code update the VM registers after each instruction, and
\ref CJITCompiler::SetBailInstructions forces the listed instructions to be
executed by the VM. With \ref CJITCompiler::JIT_LOG the bytecode and the generated
machine code are written to the log file, optionally only for the functions whose
name contains the filter string given to \ref CJITCompiler::SetLogFile.

\section doc_addon_jit_4 How it works

The native and C++ backends use the same registered-call description, produced by
JIT_DescribeSystemCall in jit_call.cpp. It records the calling convention, implicit
object and return arguments, exact value sizes, script-stack offsets, and ownership
actions. Each backend checks its own ABI capabilities before lowering the call.
The AOT key includes this description's portable fields, never engine-local function
or behaviour addresses. Changes to the generated-code contract invalidate old AOT
tables through JIT_AOT_FORMAT_VERSION.

POD copies use asCScriptEngine::GetCopySize in all three executors. The COPY
instruction retains its rounded dword count for bytecode compatibility, while the
registered type supplies the exact byte count used for memory access and AOT keys.

Context preparation, exception continuation, and execution finalization belong to
asCContext. The interpreter, CJITCompiler host entry, and CJITCall all use these
transitions; the JIT runtime only handles entering native code and its call limit.
Suspend requests and reference-counting flags use atomic accesses in engine and
AOT C++ code without changing the public asSVMRegisters layout.

Each script function is compiled to one native function with the signature of
\ref asJITFunction. The argument stored in the JitEntry instructions is the index
of the entry point, and the native function starts by jumping to the code for that
position. The stack pointer and the value register of the VM are kept in machine
registers while executing natively, and so are the primitive local variables that
are never accessed through their address. Everything is written back to the VM
before a registered function or another script function is called, before the
line callback is invoked, and before returning to the VM.

The deferred functions of the \ref doc_addon_jit_tiered "tiered compilation" all
share one native function, which the VM calls at the JitEntry instructions whose
argument holds a count besides the index. It counts down, and when the count runs
out it compiles the function and continues in the compiled code at the entry point
with that index. The other JitEntry instructions have the argument 0 until then,
so the VM goes on past them without leaving the interpreter loop.

Compare instructions are fused with the following conditional jump or test, so a
condition in the script becomes a single compare-and-branch. Registered functions
are called directly where possible, and otherwise through the same code as the VM
uses. Calls to other script functions are made natively by calling the native
code of the callee directly, falling back to the VM when the callee isn't compiled
or when the depth of nested native calls exceeds the limit set with
\ref CJITCompiler::SetNativeCallDepth.

The calls of short script functions are compiled in place instead, and so are the
calls that those make in turn, down to 4 levels. The virtual and interface methods
are compiled in place for the only class of the module that implements them, which
the object is checked for, and so are the virtual methods that all the classes of
the module implementing them inherit, for which the table of virtual functions of
the class of the object is checked for the method. The objects of other classes,
such as those of other modules that derive from shared classes, call the methods
as usual. Calling a method that 3 classes inherit in a loop took 0.007 seconds
instead of 0.026 for 10 million calls when it is compiled in place. The methods that
several classes implement differently are compiled in place for the classes that the
\ref doc_addon_jit_profiles "profile" has seen, once the function is compiled again.
Until then each such call compares the class of the object with those it has noted,
and notes the class if there is room, and counts down the count that all the calls
of the code share. The call compiled in place for the classes compares the class of
the object with each of them, and only the objects of other classes are noted and
count down. The function is compiled again by a call
of the add-on, which the code makes when the count runs out. The calls through
function pointers are compiled in place for the script functions that the pointer
is compared with, see \ref doc_addon_jit_profiles "Profiles". Recursive
functions and functions with catch blocks are always called. The code
compiled in place works on the stack frame that the function would have if it was
called, so when the VM is needed there, for example to raise an exception, and
when it calls registered functions, releases objects, or calls the script
functions that aren't compiled in place, the call states of the inlined functions
are created and the VM and the called functions see the same call stack as
without the inlining. The registered function calls and releases that follow each
other share the call states. The functions compiled in place that only read or
release the handles passed to them borrow the references of the caller on 64bit
hosts, where the variable passed holds a reference that nothing changes until the
function returns, instead of adding and releasing references of their own. They
only get references of their own where the VM takes over their call states.
Likewise a method compiled in place that neither calls nor releases anything
borrows the reference of the handle it is called on when the handle was read from
memory, like an element of an array of handles in a loop such as
'for( uint i = 0; i < list.length(); i++ ) list[i].update(dt);'. On an Apple M5
that loop takes 2.6 nanoseconds per element instead of 4.4. The methods that return
a value are lent the reference the same way, as in 's += list[i].area();'. The
handle gets a reference of its own where the VM takes over or another class's
method is called instead. The arguments are still pushed on the stack of the VM,
but the function compiled in place takes those of its parameters that it holds in
registers, and the pointer of the object of a method, from the registers they were
pushed from. The address of a member and the pointer read from it, which the
instructions ADDSi and RDSPtr compute on the top of the stack, stay in registers as
well, so that the indexers and length queries compiled in place, and the methods
compiled in place that are called on a member, take them without reading the stack.
That takes a loop summing the member array of a script class from 1.5 to 1.3
nanoseconds per element on an Apple M5. An object returned through the object
register by a function compiled in place, and an object created by a constructor
compiled in place and returned by the factory, are passed on in a register too,
without going through the object register of the VM. That takes the loop adding
script-class 2D vectors from 11.6 to 7.9 nanoseconds per iteration on an Apple M5.
\ref CJITCompiler::SetMaxInlineSize sets the size of the largest function that is
compiled in place.

Exceptions are never raised from the native code. When a division by zero, a null
pointer access, or similar is detected, the native code returns to the VM at the
faulting instruction and the VM raises the exception with the usual message and
line number.

The native functions that can let a C++ exception through, i.e. those that call
registered functions directly or other script functions natively, are entered from
the VM through a helper function with a try/catch block. When it catches an
exception it does what the VM does for an exception thrown by a registered
function: the translate callback set with
\ref asIScriptEngine::SetTranslateAppExceptionCallback "SetTranslateAppExceptionCallback"
is invoked, and a script exception is raised at the call.

*/
