// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#include "libGLESv2/mesh/MeshShaderTranslator.h"

#include <algorithm>
#include <vector>
#include "compiler/preprocessor/DiagnosticsBase.h"
#include "compiler/preprocessor/DirectiveHandlerBase.h"
#include "compiler/preprocessor/Preprocessor.h"
#include "compiler/preprocessor/Token.h"
#include "compiler/translator/HierarchicalDepthSource.h"

namespace nge
{
namespace
{
namespace pp = angle::pp;
using std::string;
using std::to_string;
using Tokens = std::vector<string>;

// Expand macros and evaluate conditional declarations with the same preprocessor as ESSL.
// Only the stage interface is lowered here. The resulting programs still go through ANGLE's
// parser, validation, reflection, resource limits and normal backend shader translation.
struct Directives final : pp::Diagnostics, pp::DirectiveHandler
{
    string error, extensions;
    bool version = false, enabled = false, directOutput = false;

    void print(ID id, const pp::SourceLocation &loc, const string &text) override
    {
        if (isError(id))
        {
            handleError(loc, string(message(id)) + " " + text);
        }
    }
    void handleError(const pp::SourceLocation &loc, const string &text) override
    {
        if (error.empty())
        {
            error = "line " + to_string(loc.line) + ": " + text;
        }
    }
    void handleVersion(const pp::SourceLocation &loc, int v, ShShaderSpec, pp::MacroSet *) override
    {
        version = v == 310;
        if (!version)
        {
            handleError(loc, "expected #version 310 es");
        }
    }
    void handlePragma(const pp::SourceLocation &, const string &name, const string &value,
                      bool stdgl) override
    {
        if (!stdgl && name == "nge_direct_mesh_outputs")
        {
            directOutput = value == "on";
        }
    }
    void handleExtension(const pp::SourceLocation &,
                         const string &name,
                         const string &behavior) override
    {
        if (name == "GL_NGE_mesh_shader")
        {
            enabled = behavior == "require" || behavior == "enable";
        }
        else
        {
            extensions += "#extension " + name + " : " + behavior + "\n";
        }
    }

    bool preprocess(const char *source, Tokens *tokens)
    {
        pp::Preprocessor ppStage(this, this,
                                 {SH_GLES3_1_SPEC, pp::WebGLExtensionDisableBehavior::Standard});
        if (!ppStage.init(1, &source, nullptr))
        {
            return false;
        }
        ppStage.predefineMacro("GL_NGE_mesh_shader", 1);
        ppStage.predefineMacro("GL_FRAGMENT_PRECISION_HIGH", 1);
        pp::Token token;
        for (;;)
        {
            ppStage.lex(&token);
            if (!error.empty())
            {
                return false;
            }
            if (token.type == pp::Token::LAST)
            {
                break;
            }
            if (tokens->size() >= 262144u || token.text.compare(0, 7, "ngeMesh") == 0)
            {
                handleError(token.location, "stage too large or reserved ngeMesh identifier");
                return false;
            }
            tokens->push_back(token.text);
        }
        if (!enabled || !version)
        {
            error = "require #version 310 es and #extension GL_NGE_mesh_shader : require";
        }
        return error.empty();
    }
};

struct Field
{
    string type, name, interpolation, precision, location;
    bool primitive = false;
};

// A deliberately bounded portable layout. vec3 consumes at most a vec4 slot in std430.
GLuint Size(const string &type)
{
    if (type == "int" || type == "uint" || type == "float")
    {
        return 4;
    }
    for (const char *prefix : {"vec", "uvec", "ivec"})
    {
        for (GLuint n = 2; n <= 4; ++n)
        {
            if (type == string(prefix) + to_string(n))
            {
                return n == 2 ? 8 : 16;
            }
        }
    }
    return 0;
}

GLuint Align(GLuint n, GLuint alignment)
{
    return (n + alignment - 1) / alignment * alignment;
}

bool Number(const string &token, GLuint *value)
{
    if (token.empty() || (token.size() > 1 && token[0] == '0'))
    {
        return false;
    }
    GLuint result = 0;
    for (size_t i = 0; i < token.size(); ++i)
    {
        char c = token[i];
        if (i && i + 1 == token.size() && (c == 'u' || c == 'U'))
        {
            break;
        }
        if (c < '0' || c > '9' || result > 65535)
        {
            return false;
        }
        result = result * 10u + static_cast<GLuint>(c - '0');
    }
    *value = result;
    return true;
}

bool Precision(const string &s)
{
    return s == "highp" || s == "mediump" || s == "lowp";
}

struct Stage
{
    string preamble, body, payload, payloadType, signature, localSize;
    bool directOutput   = false;
    bool portableNative = true;
    bool hiZ            = false;
    std::vector<string> inputBlocks;
    string inputUses;
    struct Uniform
    {
        string declaration, type, name;
        GLuint slots;
    };
    std::vector<Uniform> uniforms;
    struct PayloadField
    {
        string name;
        GLuint length;
    };
    std::vector<PayloadField> payloadFields;
    GLuint payloadBytes = 0, vertices = 0, primitives = 0, degree = 0;
    std::vector<Field> fields;
    bool cull = false, pointSize = false;

    bool parsePayload(const Tokens &t)
    {
        if (payload.empty())
        {
            return true;
        }
        // The payload is copied once per parent, never once per emitted group.
        for (size_t i = 0; i + 2 < t.size(); ++i)
        {
            if (t[i] != "struct" || t[i + 1] != payloadType || t[i + 2] != "{")
            {
                continue;
            }
            size_t j = i + 3;
            while (j < t.size() && t[j] != "}")
            {
                if (Precision(t[j]))
                {
                    ++j;
                }
                if (j + 2 >= t.size())
                {
                    return false;
                }
                GLuint size = Size(t[j]);
                if (!size)
                {
                    return false;
                }
                const string &name = t[j + 1];
                j += 2;
                GLuint count = 1;
                bool array   = t[j] == "[";
                if (array)
                {
                    if (j + 3 >= t.size() || !Number(t[j + 1], &count) || !count || count > 1024 ||
                        t[j + 2] != "]")
                    {
                        return false;
                    }
                    j += 3;
                }
                if (t[j++] != ";")
                {
                    return false;
                }
                payloadFields.push_back({name, array ? count : 0u});
                payloadBytes = Align(payloadBytes, size) + count * size;
                if (payloadBytes > 16384)
                {
                    return false;
                }
            }
            if (!payloadBytes || j >= t.size())
            {
                return false;
            }
            payloadBytes = Align(payloadBytes, 16);
            for (size_t x = i; x <= j; ++x)
            {
                signature += t[x] + " ";
            }
            return true;
        }
        return false;
    }

    // A task payload often contains a long list of meshlet indices. Distribute array
    // transfers over all lanes instead of copying an entire struct on lane zero.
    string transferPayload(const string &dst, const string &src) const
    {
        string result;
        for (const PayloadField &f : payloadFields)
        {
            if (f.length)
            {
                result +=
                    "    for (uint ngeMeshI = gl_LocalInvocationIndex; ngeMeshI < " +
                    to_string(f.length) +
                    "u; ngeMeshI += gl_WorkGroupSize.x*gl_WorkGroupSize.y*gl_WorkGroupSize.z)\n"
                    "        " +
                    dst + "." + f.name + "[ngeMeshI] = " + src + "." + f.name + "[ngeMeshI];\n";
            }
            else
            {
                result += "    if (gl_LocalInvocationIndex == 0u) " + dst + "." + f.name + " = " +
                          src + "." + f.name + ";\n";
            }
        }
        return result;
    }

    bool output(const Tokens &t, size_t i, size_t end)
    {
        if (end < i + 3 || t[end - 1] != "]" || t[end - 2] != "[")
        {
            return false;
        }
        Field f;
        f.name = t[end - 3];
        if (t[i] == "layout")
        {
            GLuint location;
            if (i + 6 >= end || t[i + 1] != "(" || t[i + 2] != "location" || t[i + 3] != "=" ||
                !Number(t[i + 4], &location) || t[i + 5] != ")")
            {
                return false;
            }
            f.location = "layout(location=" + to_string(location) + ") ";
            i += 6;
        }
        bool outputSeen = false;
        for (; i < end - 3; ++i)
        {
            const string &s = t[i];
            if (s == "out")
            {
                outputSeen = true;
            }
            else if (s == "perprimitiveEXT")
            {
                f.primitive = true;
            }
            else if (s == "flat" || s == "smooth" || s == "centroid")
            {
                f.interpolation += s + " ";
            }
            else if (Precision(s))
            {
                f.precision = s + " ";
            }
            else if (Size(s) && f.type.empty())
            {
                f.type = s;
            }
            else
            {
                return false;
            }
        }
        if (!outputSeen || f.type.empty() || fields.size() >= 32)
        {
            return false;
        }
        if (f.primitive)
        {
            f.interpolation = "flat ";
        }
        fields.push_back(f);
        return true;
    }

    bool parse(const char *source, bool task, string *log)
    {
        Tokens t;
        Directives d;
        if (!d.preprocess(source, &t))
        {
            *log = d.error;
            return false;
        }
        preamble =
            "#version 310 es\n" + d.extensions + "precision highp float; precision highp int;\n";
        string local;
        int depth  = 0;
        bool start = true, entry = false;
        for (size_t i = 0; i < t.size(); ++i)
        {
            const string &s = t[i];
            if (depth == 0 && start)
            {
                if (s == "taskPayloadSharedEXT")
                {
                    if (!payload.empty() || i + 3 >= t.size() || t[i + 3] != ";")
                    {
                        return false;
                    }
                    payloadType = t[i + 1];
                    payload     = t[i + 2];
                    body += "shared " + payloadType + " " + payload + ";\n";
                    i += 3;
                    continue;
                }
                if (s == "layout" && i + 2 < t.size() && t[i + 1] == "(")
                {
                    size_t j = i + 2;
                    while (j < t.size() && t[j] != ")")
                    {
                        ++j;
                    }
                    if (j + 2 >= t.size())
                    {
                        return false;
                    }
                    if (t[j + 1] == "in" && t[j + 2] == ";")
                    {
                        if (!local.empty() || t[i + 2].find("local_size_") != 0)
                        {
                            return false;
                        }
                        for (; i <= j + 2; ++i)
                        {
                            local += t[i] + " ";
                        }
                        --i;
                        continue;
                    }
                    if (t[j + 1] == "out" && t[j + 2] == ";")
                    {
                        if (task)
                        {
                            return false;
                        }
                        size_t k = i + 2;
                        while (k < j)
                        {
                            const string &key = t[k++];
                            if (key == "points" || key == "lines" || key == "triangles")
                            {
                                if (degree)
                                {
                                    return false;
                                }
                                degree = key == "points" ? 1 : key == "lines" ? 2 : 3;
                            }
                            else
                            {
                                GLuint *limit = key == "max_vertices"     ? &vertices
                                                : key == "max_primitives" ? &primitives
                                                                          : nullptr;
                                if (!limit || *limit || k + 1 >= j || t[k++] != "=" ||
                                    !Number(t[k++], limit) || !*limit || *limit > 256)
                                {
                                    return false;
                                }
                            }
                            if (k < j && t[k++] != ",")
                            {
                                return false;
                            }
                        }
                        i = j + 2;
                        continue;
                    }
                }
                if (!task &&
                    ((s == "layout" && i + 2 < t.size() && t[i + 2] == "location") || s == "out" ||
                     s == "flat" || s == "smooth" || s == "perprimitiveEXT" || s == "centroid"))
                {
                    size_t j = i;
                    while (j < t.size() && t[j] != ";")
                    {
                        ++j;
                    }
                    if (j == t.size() || !output(t, i, j))
                    {
                        return false;
                    }
                    i = j;
                    continue;
                }
            }
            if (s == "{")
            {
                ++depth;
            }
            else if (s == "}" && --depth < 0)
            {
                return false;
            }
            start = s == ";" || s == "}";
            if (s == "main")
            {
                body += "ngeMeshMain";
            }
            else if (s == "gl_WorkGroupID")
            {
                body += "ngeMeshID";
            }
            else if (s == "gl_NumWorkGroups")
            {
                body += "ngeMeshGrid";
            }
            else if (s == "gl_GlobalInvocationID")
            {
                body += "(ngeMeshID * gl_WorkGroupSize + gl_LocalInvocationID)";
            }
            else if (s == "EmitMeshTasksEXT" || s == "SetMeshOutputsEXT")
            {
                if (task != (s == "EmitMeshTasksEXT") || entry)
                {
                    return false;
                }
                entry = true;
                body += "ngeMeshEmit";
            }
            else if (s == "gl_MeshVerticesEXT" || s == "gl_Position" || s == "gl_PointSize" ||
                     s == "gl_MeshPrimitivesEXT" || s == "gl_CullPrimitiveEXT" ||
                     s == "gl_PrimitiveTriangleIndicesEXT" || s == "gl_PrimitiveLineIndicesEXT" ||
                     s == "gl_PrimitivePointIndicesEXT")
            {
                pointSize |= s == "gl_PointSize";
                cull |= s == "gl_CullPrimitiveEXT";
                body += "ngeMesh" + s.substr(s.find("gl_Mesh") == 0 ? 7 : 3);
            }
            else
            {
                bool field = false;
                for (const Field &f : fields)
                {
                    field |= f.name == s && i && t[i - 1] != ".";
                }
                body += field ? "ngeMeshOut_" + s : s;
            }
            body += start ? "\n" : " ";
        }
        directOutput   = d.directOutput && !task && !pointSize && !cull && degree == 3;
        localSize      = local;
        hiZ            = d.extensions == "#extension GL_NGE_hierarchical_depth : require\n" ||
                         d.extensions == "#extension GL_NGE_hierarchical_depth : enable\n";
        portableNative = d.extensions.empty() || hiZ;
        // The native path can alias read-only, explicitly bound std430 streams. Keep
        // all other resources on the ordinary program so updates have a single owner.
        for (size_t i = 0; i < t.size() && portableNative; ++i)
        {
            if (t[i] == "uniform")
            {
                const size_t j     = i + 1 + (i + 1 < t.size() && Precision(t[i + 1]) ? 1 : 0);
                const bool binding = i >= 6 && t[i - 6] == "layout" && t[i - 5] == "(" &&
                                     t[i - 4] == "binding" && t[i - 3] == "=" && t[i - 1] == ")";
                if (j + 2 >= t.size() || t[j + 2] != ";" || (i && t[i - 1] == ")" && !binding))
                {
                    portableNative = false;
                    break;
                }
                const auto &type = t[j];
                GLuint slots     = Size(type) || type == "bool" ? 1
                                   : type == "mat4"             ? 4
                                   : type == "mat3"             ? 3
                                   : type == "mat2"             ? 2
                                                                : 0;
                if (!slots && type != "sampler2D")
                {
                    portableNative = false;
                    break;
                }
                string declaration;
                for (size_t n = binding ? i - 6 : i; n <= j + 1; ++n)
                {
                    declaration += t[n] + " ";
                }
                uniforms.push_back({declaration + ";", type, t[j + 1], slots});
            }
            if (t[i] == "atomic_uint" || t[i] == "shared")
            {
                portableNative = false;
            }
            if (t[i] != "buffer")
            {
                continue;
            }
            if (i < 9 || i + 9 >= t.size() || t[i - 1] != "readonly" || t[i - 2] != ")" ||
                t[i - 4] != "=" || t[i - 5] != "binding" || t[i - 6] != "," ||
                t[i - 7] != "std430" || t[i - 8] != "(" || t[i - 9] != "layout" ||
                t[i + 2] != "{" || t[i + 5] != "[" || t[i + 6] != "]" || t[i + 7] != ";" ||
                t[i + 8] != "}" || t[i + 9] != ";")
            {
                portableNative = false;
                break;
            }
            // Materialize the declaration only once if both stages read it.
            // A stream element may also be a user struct such as a meshlet bound.
            if (!Size(t[i + 3]))
            {
                for (size_t j = 0; j + 2 < i; ++j)
                {
                    if (t[j] != "struct" || t[j + 1] != t[i + 3] || t[j + 2] != "{")
                    {
                        continue;
                    }
                    string element;
                    for (; j < i && t[j] != "}"; ++j)
                    {
                        element += t[j] + " ";
                    }
                    inputBlocks.push_back(element + "};");
                    break;
                }
            }
            string block;
            for (size_t j = i - 9; j <= i + 9; ++j)
            {
                block += t[j] + " ";
            }
            inputBlocks.push_back(block);
            inputUses += "gl_Position.x+=float(" + t[i + 4] + ".length());\n";
        }
        preamble += local + "\n";
        body += "\nprecision highp int; precision highp float;\n";
        if (!parsePayload(t))
        {
            *log = "payload requires a named struct with scalar or vector fields and fixed arrays";
            return false;
        }
        return !depth && entry && !local.empty() && (task || (degree && vertices && primitives));
    }
};

string Block(GLuint binding, const string &qualifier, const string &name, const string &members)
{
    return "layout(std430,binding=" + to_string(binding) + ") " + qualifier + " buffer ngeMesh" +
           name + " { " + members + " };\n";
}

// 0..4: GLES draw command. 5: vertex cursor. 6..8: child dispatch.
// 9..11: user grid. 12: batch base. 13..15: parent dispatch. Child records follow.
string Control(GLuint b)
{
    return Block(b, "", "Control", "uint ngeMeshCmd[];");
}

const char kCommon[] = R"(
uvec3 ngeMeshID;
uvec3 ngeMeshGrid;
uvec3 ngeMeshUnpack(uint group, uvec3 grid) {
    return uvec3(group % grid.x, group / grid.x % grid.y, group / (grid.x * grid.y));
}
bool ngeMeshFits(uvec3 grid, uint limit) {
    return all(greaterThan(grid, uvec3(0u))) && grid.x <= limit &&
        grid.y <= limit / grid.x && grid.z <= limit / (grid.x * grid.y);
}
)";

const char kParent[] = R"(
    if (gl_WorkGroupID.x >= ngeMeshCmd[13]) return;
    ngeMeshGrid = uvec3(ngeMeshCmd[9], ngeMeshCmd[10], ngeMeshCmd[11]);
    ngeMeshID = ngeMeshUnpack(ngeMeshCmd[12] + gl_WorkGroupID.x, ngeMeshGrid);
)";

string Payload(const Stage &s, GLuint b, const string &access)
{
    if (s.payload.empty())
    {
        return "";
    }
    return Block(b + 3, access, "PayloadBlock", s.payloadType + " ngeMeshPayload[];");
}

string TaskSource(const Stage &t, GLuint b, GLuint maxChildren)
{
    string s = t.preamble + Control(b) + kCommon + R"(
shared uvec3 ngeMeshChildren;
#define ngeMeshEmit(x,y,z) if (gl_LocalInvocationIndex == 0u) { ngeMeshChildren = uvec3(x,y,z); return; } else return
shared uint ngeMeshFirst;
)" + t.body + Payload(t, b, "writeonly") +
               "\nvoid main() {\n" + kParent;
    s += "    if (gl_LocalInvocationIndex == 0u) ngeMeshChildren = uvec3(0u);\n    "
         "ngeMeshMain();\n    barrier();\n    if (!ngeMeshFits(ngeMeshChildren," +
         to_string(maxChildren) + "u)) return;\n";
    s += R"(
    uint n = ngeMeshChildren.x * ngeMeshChildren.y * ngeMeshChildren.z;
    if (gl_LocalInvocationIndex == 0u) {
        ngeMeshFirst = atomicAdd(ngeMeshCmd[6], n);
)";
    s += "    }\n";
    s += t.transferPayload("ngeMeshPayload[gl_WorkGroupID.x]", t.payload);
    s += R"(
    barrier();
    for (uint i = gl_LocalInvocationIndex; i < n;
         i += gl_WorkGroupSize.x * gl_WorkGroupSize.y * gl_WorkGroupSize.z) {
        uint at = 16u + (ngeMeshFirst + i) * 5u;
        ngeMeshCmd[at] = gl_WorkGroupID.x;
        ngeMeshCmd[at+1u] = i;
        ngeMeshCmd[at+2u] = ngeMeshChildren.x;
        ngeMeshCmd[at+3u] = ngeMeshChildren.y;
        ngeMeshCmd[at+4u] = ngeMeshChildren.z;
    }
}
)";
    return s;
}

// Reuse the preprocessed user functions and shared interface of the portable path.
// Native groups export directly to the rasterizer, with no global geometry allocator.
void BuildNative(const Stage &m, const Stage *t, GLuint maxChildren, gl::NativeMeshSource *out)
{
    out->vertices   = m.vertices;
    out->primitives = m.primitives;
    out->degree     = m.degree;
    out->pointSize  = m.pointSize;
    out->cull       = m.cull;
    const string nv = to_string(m.vertices), np = to_string(m.primitives);
    const string pre =
        "#version 460\n#extension GL_EXT_mesh_shader : require\n"
        "#define ngeMeshID gl_WorkGroupID\n#define ngeMeshGrid gl_NumWorkGroups\n";
    out->payload    = m.payload;
    bool valid      = true;
    auto nativeBody = [&](const Stage &stage) {
        string body = stage.body;
        string members;
        for (const auto &u : stage.uniforms)
        {
            const size_t at = body.find(u.declaration);
            if (at == string::npos)
            {
                valid = false;
                return string();
            }
            body.erase(at, u.declaration.size());
            if (u.slots == 0)
            {
                body = "uniform highp sampler2D " + u.name + ";\n" + body;
                out->values.push_back({u.name, 0, 0, &stage == t});
                continue;
            }
            members += "layout(offset=" + to_string(out->slots * 16) + ") " + u.type + " " +
                       u.name + ";\n";
            out->values.push_back({u.name, out->slots, u.slots, &stage == t});
            out->slots += u.slots;
        }
        if (!members.empty())
        {
            body = "NGE_UNIFORM_LAYOUT uniform ngeMeshParameters {\n" + members + "};\n" + body;
        }
        if (stage.hiZ)
        {
            // Share the conservative screen, box and sphere tests with ESSL.
            // glslang resolves the same three overloads in the Vulkan source.
            const string helpers(sh::kHiZSource);
            body =
                "#define angleHiZScreen hiZQueryNGE\n#define angleHiZBox hiZQueryNGE\n"
                "#define angleHiZSphere hiZQueryNGE\n" +
                helpers.substr(helpers.find("bool ngeFinite(")) + body;
        }
        if (!stage.payload.empty())
        {
            const string decl = "shared " + stage.payloadType + " " + stage.payload + ";";
            body.replace(body.find(decl), 6, "taskPayloadSharedEXT");
        }
        return body;
    };
    if (t)
    {
        out->task =
            pre + t->localSize + "\n" +
            string(kCommon).substr(string(kCommon).find("bool ngeMeshFits")) + R"(
shared uvec3 ngeChildren;
#define ngeMeshEmit(x,y,z) if (gl_LocalInvocationIndex == 0u) { ngeChildren = uvec3(x,y,z); return; } else return
)" + nativeBody(*t) +
            R"(
void main(){
    if (gl_LocalInvocationIndex == 0u) ngeChildren = uvec3(0u);
    ngeMeshMain();
    barrier();
    uvec3 grid = ngeMeshFits(ngeChildren,)" +
            to_string(maxChildren) +
            "u) ? ngeChildren : uvec3(0u);\n    EmitMeshTasksEXT(grid.x,grid.y,grid.z);\n}\n";
    }
    const string topology = m.degree == 1 ? "points" : m.degree == 2 ? "lines" : "triangles";
    const string indices  = m.degree == 1   ? "PrimitivePointIndicesEXT"
                            : m.degree == 2 ? "PrimitiveLineIndicesEXT"
                                            : "PrimitiveTriangleIndicesEXT";
    string mesh           = pre + m.localSize + "\nlayout(" + topology + ",max_vertices=" + nv +
                            ",max_primitives=" + np + ") out;\n";
    // A direct writer supplies valid counts and indices and never reads an output.
    // Keep staging for depth remapping, which needs to modify every exported position.
    if (m.directOutput)
    {
        mesh += R"(
#ifndef NGE_VULKAN_DEPTH_CORRECTION
#define NGE_EXPORT_DIRECT 1
#define ngeMeshVerticesEXT gl_MeshVerticesEXT
#define ngeMeshPosition gl_Position
#define ngeMeshPrimitiveTriangleIndicesEXT gl_PrimitiveTriangleIndicesEXT
#else
)";
    }
    mesh +=
        "struct ngePosition { vec4 ngeMeshPosition; float ngeMeshPointSize; };\n"
        "shared ngePosition ngeMeshVerticesEXT[" +
        nv + "];\nshared " + (m.degree == 1 ? string("uint") : "uvec" + to_string(m.degree)) +
        " ngeMesh" + indices + "[" + np + "];\n";
    if (m.cull)
    {
        mesh +=
            "struct ngeCull { bool ngeMeshCullPrimitiveEXT; }; shared ngeCull "
            "ngeMeshPrimitivesEXT[" +
            np + "];\n";
    }
    if (m.directOutput)
    {
        mesh += "#endif\n";
    }
    const string meshBody = nativeBody(m);
    if (!valid)
    {
        return;
    }
    string vertex = "#version 310 es\nprecision highp float; precision highp int;\n";
    string init, copyV, copyP;
    for (const auto &v : out->values)
    {
        if (v.slots == 0)
        {
            const string alias = (v.task ? "ngeMeshT_" : "ngeMeshM_") + v.name;
            vertex += "uniform highp sampler2D " + alias + ";\n";
            init += "gl_Position.x+=texelFetch(" + alias + ",ivec2(0),0).x;\n";
        }
    }
    if (out->slots)
    {
        // The interface program reserves a std140 slot per vector or matrix
        // column. Vulkan consumes these bytes from its ordinary uniform ring.
        vertex += "uniform highp uvec4 ngeMeshValues[" + to_string(out->slots) + "];\n";
        init += "gl_Position.x+=float(ngeMeshValues[" + to_string(out->slots - 1) + "].x);\n";
    }
    for (const auto &f : m.fields)
    {
        GLuint location = static_cast<GLuint>(out->fields.size());
        if (!f.location.empty() && f.location != "layout(location=" + to_string(location) + ") ")
        {
            return;
        }
        if (m.fields.size() > 1 && f.location.empty())
        {
            return;
        }
        out->fields.push_back({f.type, f.name, f.primitive, location});
        const string prefix = "layout(location=" + to_string(location) + ") ";
        vertex +=
            f.location + f.interpolation + "out " + f.precision + f.type + " " + f.name + ";\n";
        init += f.name + "=" + f.type + "(0);\n";
        mesh += prefix + (f.primitive ? "perprimitiveEXT " : f.interpolation) + "out " + f.type +
                " ngeOut" + f.name + "[];\n";
        if (m.directOutput)
        {
            mesh += "#ifdef NGE_EXPORT_DIRECT\n#define ngeMeshOut_" + f.name + " ngeOut" +
                    f.name + "\n#else\n";
        }
        mesh +=
            "shared " + f.type + " ngeMeshOut_" + f.name + "[" + (f.primitive ? np : nv) + "];\n";
        if (m.directOutput)
        {
            mesh += "#endif\n";
        }
        (f.primitive ? copyP : copyV) += "ngeOut" + f.name + "[i]=ngeMeshOut_" + f.name + "[i];\n";
    }
    for (const Stage *stage : {&m, t})
    {
        if (!stage)
        {
            continue;
        }
        for (const auto &block : stage->inputBlocks)
        {
            if (vertex.find(block) == string::npos)
            {
                vertex += block + "\n";
            }
        }
        init += stage->inputUses;
    }
    out->vertex = vertex + "void main(){ gl_Position=vec4(0.0,0.0,0.0,1.0);\n" + init + "}\n";
    mesh += R"(
#ifdef NGE_EXPORT_DIRECT
#define ngeMeshEmit(v,p) SetMeshOutputsEXT(v,p)
#else
shared uvec2 ngeMeshCounts;
#define ngeMeshEmit(v,p) { if (gl_LocalInvocationIndex == 0u) ngeMeshCounts = uvec2(v,p); }
#endif
)" + meshBody +
            R"(
#ifdef NGE_EXPORT_DIRECT
void main() { ngeMeshMain(); }
#else
void main() {
    uint stride = gl_WorkGroupSize.x*gl_WorkGroupSize.y*gl_WorkGroupSize.z;
    if (gl_LocalInvocationIndex == 0u) ngeMeshCounts = uvec2(0u);
)";
    if (m.cull)
    {
        mesh +=
            "for(uint i=gl_LocalInvocationIndex; i<" + np +
            "u; i+=stride) ngeMeshPrimitivesEXT[i].ngeMeshCullPrimitiveEXT=false;\nbarrier();\n";
    }
    mesh +=
        "ngeMeshMain();\nbarrier();\nuvec2 n=ngeMeshCounts;\n"
        "if(n.x>" +
        nv + "u || n.y>" + np +
        "u || n.x==0u || n.y==0u) n=uvec2(0u);\n"
        "SetMeshOutputsEXT(n.x,n.y);\n"
        "for(uint i=gl_LocalInvocationIndex;i<n.x;i+=stride){\n"
        "vec4 pos=ngeMeshVerticesEXT[i].ngeMeshPosition;\n"
        "#ifdef NGE_VULKAN_DEPTH_CORRECTION\n"
        "pos.z=(pos.z+pos.w)*0.5;\n"
        "#endif\n"
        "gl_MeshVerticesEXT[i].gl_Position=pos;\n";
    if (m.pointSize)
    {
        mesh += "gl_MeshVerticesEXT[i].gl_PointSize=ngeMeshVerticesEXT[i].ngeMeshPointSize;\n";
    }
    mesh +=
        copyV + "}\nfor(uint i=gl_LocalInvocationIndex;i<n.y;i+=stride){\ngl_" + indices + "[i]=";
    // Some CPU Vulkan compilers fail to lower CullPrimitiveEXT. An empty
    // triangle covers no samples and also works on the Metal path.
    if (m.cull && m.degree == 3)
    {
        mesh += "ngeMeshPrimitivesEXT[i].ngeMeshCullPrimitiveEXT ? uvec3(0u) : ";
    }
    mesh += "min(ngeMesh" + indices + "[i],n.x-1u);\n";
    if (m.cull && m.degree != 3)
    {
        mesh +=
            "gl_MeshPrimitivesEXT[i].gl_CullPrimitiveEXT=ngeMeshPrimitivesEXT[i]."
            "ngeMeshCullPrimitiveEXT;\n";
    }
    out->mesh = mesh + copyP + "}\n}\n#endif\n";
}

void BuildMesh(const Stage &m, bool hasTask, GLuint b, gl::MeshProgramNGE *p, MeshSources *out)
{
    const string nv = to_string(m.vertices), np = to_string(m.primitives);
    const string indexType = m.degree == 1 ? "uint" : m.degree == 2 ? "uvec2" : "uvec3";
    const string indices   = m.degree == 1   ? "ngeMeshPrimitivePointIndicesEXT"
                             : m.degree == 2 ? "ngeMeshPrimitiveLineIndicesEXT"
                                             : "ngeMeshPrimitiveTriangleIndicesEXT";
    const string degree    = to_string(m.degree) + "u";
    p->topology            = m.degree == 1 ? GL_POINTS : m.degree == 2 ? GL_LINES : GL_TRIANGLES;
    p->indexed             = true;
    string v               = "struct ngeMeshVertex { vec4 ngeMeshPos;\n";
    string f               = "struct ngeMeshPrimitive { " + indexType + " ngeMeshIds;\n";
    string outputs, vertexCopy, primitiveCopy, vertexInterface, vertexOutput;
    GLuint vSize = 16, fSize = Size(indexType);
    if (m.pointSize)
    {
        v += "float ngeMeshSize;\n";
        vSize += 4;
        vertexCopy += "ngeMeshVerts[v+i].ngeMeshSize = ngeMeshVerticesEXT[i].ngeMeshPointSize;\n";
        vertexOutput += "gl_PointSize = ngeMeshVerts[ngeMeshJ].ngeMeshSize;\n";
    }
    for (const Field &field : m.fields)
    {
        const string &name = field.name;
        const string decl  = field.precision + field.type + " " + name;
        string &record     = field.primitive ? f : v;
        GLuint &size       = field.primitive ? fSize : vSize;
        size               = Align(size, Size(field.type)) + Size(field.type);
        record += decl + ";\n";
        outputs += "shared " + field.precision + field.type + " ngeMeshOut_" + name + "[" +
                   (field.primitive ? np : nv) + "];\n";
        vertexInterface += field.location + field.interpolation + "out " + decl + ";\n";
        if (field.primitive)
        {
            p->indexed = false;
            primitiveCopy += "ngeMeshPrims[k+dst]." + name + " = ngeMeshOut_" + name + "[i];\n";
            vertexOutput += name + " = ngeMeshPrims[ngeMeshK]." + name + ";\n";
        }
        else
        {
            vertexCopy += "ngeMeshVerts[v+i]." + name + " = ngeMeshOut_" + name + "[i];\n";
            vertexOutput += name + " = ngeMeshVerts[ngeMeshJ]." + name + ";\n";
        }
    }
    // A conservative std430 bound per group. No storage scales with the full draw size.
    p->vertexBytes    = Align(vSize, 16) * m.vertices;
    p->primitiveBytes = (p->indexed ? m.degree * 4 : Align(fSize, 16)) * m.primitives;
    v += "};\n";
    f += "};\n";
    string records    = v + (p->indexed ? "" : f);
    string vertices   = "ngeMeshVertex ngeMeshVerts[];";
    string primitives = p->indexed ? "uint ngeMeshIndices[];" : "ngeMeshPrimitive ngeMeshPrims[];";
    string cs         = m.preamble + Control(b) + kCommon + records +
                        Block(b + 1, "writeonly", "VertexData", vertices) +
                        Block(b + 2, "writeonly", "PrimitiveData", primitives) + outputs;
    cs += "struct ngeMeshPositionRecord { vec4 ngeMeshPosition; " +
          string(m.pointSize ? "float ngeMeshPointSize;" : "") + " };\n";
    cs += "shared ngeMeshPositionRecord ngeMeshVerticesEXT[" + nv + "];\n";
    cs += "shared " + indexType + " " + indices + "[" + np + "];\n";
    if (m.cull)
    {
        cs +=
            "struct ngeMeshCull { bool ngeMeshCullPrimitiveEXT; };\nshared ngeMeshCull "
            "ngeMeshPrimitivesEXT[" +
            np + "];\n";
        if (m.primitives > 1)
        {
            cs += "shared uint ngeMeshMasks[" + to_string((m.primitives + 7u) / 8u) + "];\n";
        }
    }
    cs += "const uint ngeMeshDegree = " + degree + ";\n";
    cs += R"(
shared uint ngeMeshV;
shared uint ngeMeshP;
shared uvec2 ngeMeshCounts;
#define ngeMeshEmit(nv,np) { if (gl_LocalInvocationIndex == 0u) ngeMeshCounts = uvec2(nv,np); }
)";
    cs += m.body + Payload(m, b, "readonly") + "\nvoid main() {\n";
    if (hasTask)
    {
        cs += R"(
    if (gl_WorkGroupID.x >= ngeMeshCmd[6]) return;
    uint at = 16u + gl_WorkGroupID.x * 5u;
    ngeMeshGrid = uvec3(ngeMeshCmd[at+2u], ngeMeshCmd[at+3u], ngeMeshCmd[at+4u]);
    ngeMeshID = ngeMeshUnpack(ngeMeshCmd[at+1u], ngeMeshGrid);
)";
        if (!m.payload.empty())
        {
            cs +=
                m.transferPayload(m.payload, "ngeMeshPayload[ngeMeshCmd[at]]") + "    barrier();\n";
        }
    }
    else
    {
        cs += kParent;
    }
    if (m.cull)
    {
        cs += "    for (uint i=gl_LocalInvocationIndex;i<" + np +
              "u;i+=gl_WorkGroupSize.x*gl_WorkGroupSize.y*gl_WorkGroupSize.z) "
              "ngeMeshPrimitivesEXT[i].ngeMeshCullPrimitiveEXT=false;\n    barrier();\n";
    }
    cs +=
        "    if (gl_LocalInvocationIndex == 0u) ngeMeshCounts = uvec2(0u);\n    ngeMeshMain();\n   "
        " barrier();\n    uint stride = gl_WorkGroupSize.x * gl_WorkGroupSize.y * "
        "gl_WorkGroupSize.z;\n";
    // Keep every lane participating up to the final workgroup barrier, even on empty output.
    cs += "    bool valid = ngeMeshCounts.x > 0u && ngeMeshCounts.x <= " + nv +
          "u && ngeMeshCounts.y > 0u && ngeMeshCounts.y <= " + np + "u;\n";
    // Pack eight visibility flags per lane. Prefix sums over at most 32 masks
    // preserve primitive order without a device-wide atomic per primitive.
    if (m.cull && m.primitives > 1)
    {
        cs += R"(
    uint words = valid ? ((ngeMeshCounts.y+7u) >> 3u) : 0u;
    for (uint w=gl_LocalInvocationIndex; w<words; w+=stride) {
        uint mask = 0u;
        uint base = w*8u;
        for (uint j=0u; j<min(8u, ngeMeshCounts.y-base); ++j) {
            if (!ngeMeshPrimitivesEXT[base+j].ngeMeshCullPrimitiveEXT) mask |= 1u << j;
        }
        ngeMeshMasks[w] = mask;
    }
    barrier();
)";
    }
    cs += "    if (gl_LocalInvocationIndex == 0u) {\n";
    if (!m.cull)
    {
        cs += "        uint live = ngeMeshCounts.y;\n";
    }
    else if (m.primitives == 1)
    {
        cs += "        uint live = ngeMeshPrimitivesEXT[0].ngeMeshCullPrimitiveEXT ? 0u : 1u;\n";
    }
    else
    {
        cs += R"(
        uint live = 0u;
        for (uint w=0u; w<words; ++w) {
            uint mask = ngeMeshMasks[w];
            ngeMeshMasks[w] = mask | (live << 8u);
            live += uint(bitCount(mask));
        }
)";
    }
    cs += R"(
        if (valid && live != 0u) {
            ngeMeshV = atomicAdd(ngeMeshCmd[5], ngeMeshCounts.x);
            ngeMeshP = atomicAdd(ngeMeshCmd[0], live * ngeMeshDegree);
        } else {
            ngeMeshP = 0xffffffffu;
        }
    }
    barrier();
    if (ngeMeshP == 0xffffffffu) return;
    uint v = ngeMeshV;
    uint k = ngeMeshP / ngeMeshDegree;
    for (uint i=gl_LocalInvocationIndex; i < ngeMeshCounts.x; i+=stride) {
        ngeMeshVerts[v+i].ngeMeshPos = ngeMeshVerticesEXT[i].ngeMeshPosition;
)";
    cs += vertexCopy +
          "    }\n    for (uint i=gl_LocalInvocationIndex; i<ngeMeshCounts.y; i+=stride) {\n";
    if (m.cull && m.primitives > 1)
    {
        cs += R"(
        uint word = ngeMeshMasks[i >> 3u];
        uint bit = 1u << (i & 7u);
        if ((word & bit) == 0u) continue;
        uint dst = (word >> 8u) + uint(bitCount(word & (bit-1u)));
)";
    }
    else
    {
        cs += "        uint dst = i;\n";
    }
    cs += "        " + indexType + " ids = min(" + indices + "[i]," + indexType +
          "(ngeMeshCounts.x-1u)) + " + indexType + "(v);\n";
    if (p->indexed)
    {
        for (GLuint i = 0; i < m.degree; ++i)
        {
            cs += "ngeMeshIndices[ngeMeshP + dst * ngeMeshDegree + " + to_string(i) + "u] = ids" +
                  (m.degree == 1 ? string() : "[" + to_string(i) + "]") + ";\n";
        }
    }
    else
    {
        cs += "ngeMeshPrims[k+dst].ngeMeshIds = ids;\n" + primitiveCopy;
    }
    out->mesh = cs + "    }\n}\n";

    // Keep hardware post-transform vertex reuse unless the fragment interface actually
    // needs a primitive identity. In that case pull vertices from the primitive stream.
    string vs = "#version 310 es\nprecision highp float; precision highp int;\n" + records;
    vs += Block(b + 1, "readonly", "VertexData", vertices);
    if (!p->indexed)
    {
        vs += Block(b + 2, "readonly", "PrimitiveData", primitives);
    }
    vs += vertexInterface + "void main() {\n    uint ngeMeshJ = uint(gl_VertexID);\n";
    if (!p->indexed)
    {
        vs += "    uint ngeMeshK = ngeMeshJ / " + degree + ";\n";
        vs += "    ngeMeshJ = ngeMeshPrims[ngeMeshK].ngeMeshIds" +
              (m.degree == 1 ? string() : "[ngeMeshJ % " + degree + "]") + ";\n";
    }
    vs += "    gl_Position = ngeMeshVerts[ngeMeshJ].ngeMeshPos;\n" + vertexOutput;
    out->vertex = vs + "}\n";
}
}  // namespace

bool TranslateMesh(const char *task,
                   const char *mesh,
                   GLuint firstBinding,
                   gl::MeshProgramNGE *p,
                   MeshSources *out,
                   string *log)
{
    Stage m, t;
    if (!m.parse(mesh, false, log))
    {
        if (log->empty())
        {
            *log = "mesh stage: invalid output declaration, local size or SetMeshOutputsEXT";
        }
        return false;
    }
    if (task)
    {
        if (!t.parse(task, true, log))
        {
            if (log->empty())
            {
                *log = "task stage: invalid layout or EmitMeshTasksEXT";
            }
            return false;
        }
        out->task       = TaskSource(t, firstBinding, p->maxChildren);
        p->payloadBytes = t.payloadBytes;
    }
    if (t.signature != m.signature)
    {
        *log = "task and mesh payload structures differ";
        return false;
    }
    BuildMesh(m, task != nullptr, firstBinding, p, out);
    if (m.portableNative && t.portableNative)
    {
        BuildNative(m, task ? &t : nullptr, p->maxChildren, &out->native);
    }
    return true;
}

string ResetShader(GLuint firstBinding)
{
    return "#version 310 es\nlayout(local_size_x=1) in;\n" + Control(firstBinding) +
           Block(firstBinding + 1, "readonly", "Input", "uint ngeMeshArgs[];") + kCommon + R"(
uniform uvec3 ngeMeshDimensions;
uniform uvec4 ngeMeshBatch;
void main() {
    uvec3 grid = ngeMeshDimensions;
    uint src = ngeMeshBatch.w;
    if (src != 0xffffffffu)
        grid = uvec3(ngeMeshArgs[src],ngeMeshArgs[src+1u],ngeMeshArgs[src+2u]);
    // A zero batch size requests just a validated native indirect command.
    if (ngeMeshBatch.y == 0u) {
        if (!ngeMeshFits(grid, ngeMeshBatch.z)) grid = uvec3(0u);
        ngeMeshCmd[0] = grid.x;
        ngeMeshCmd[1] = grid.y;
        ngeMeshCmd[2] = grid.z;
        ngeMeshCmd[3] = 0u;
        return;
    }
    uint count = 0u;
    if (ngeMeshFits(grid, ngeMeshBatch.z)) {
        uint n = grid.x * grid.y * grid.z;
        count = min(n - min(n, ngeMeshBatch.x), ngeMeshBatch.y);
    }
    ngeMeshCmd[0]=0u; ngeMeshCmd[1]=1u; ngeMeshCmd[2]=0u; ngeMeshCmd[3]=0u;
    ngeMeshCmd[4]=0u; ngeMeshCmd[5]=0u;
    ngeMeshCmd[6]=0u; ngeMeshCmd[7]=1u; ngeMeshCmd[8]=1u;
    ngeMeshCmd[9]=grid.x; ngeMeshCmd[10]=grid.y; ngeMeshCmd[11]=grid.z;
    ngeMeshCmd[12]=ngeMeshBatch.x;
    ngeMeshCmd[13]=count; ngeMeshCmd[14]=1u; ngeMeshCmd[15]=1u;
}
)";
}
}  // namespace nge
