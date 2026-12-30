package com.onemillionworlds.tamarin.gradle.tasks;

import com.onemillionworlds.tamarin.gradle.XmlHelper;
import com.onemillionworlds.tamarin.gradle.tasks.generators.ConstantsGenerator;
import com.onemillionworlds.tamarin.gradle.tasks.generators.EnumGenerator;
import com.onemillionworlds.tamarin.gradle.tasks.generators.HandleGenerator;
import com.onemillionworlds.tamarin.gradle.tasks.generators.StructGenerator;
import com.onemillionworlds.tamarin.gradle.tasks.generators.X10CGenerator;
import com.onemillionworlds.tamarin.gradle.tasks.generators.X10Generator;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.AtomParser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.ConstParser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.DefinePasser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.EnumParser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.EnumValues;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.FlagsParser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.FunctionParser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.HandleParser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.IntTypeDefPasser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.LongTypeDefPasser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.StructParser;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.TypeAliases;
import com.onemillionworlds.tamarin.gradle.tasks.parsers.XmlStructParser;
import com.onemillionworlds.tamarin.gradle.tasks.utility.IfDefParser;
import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.StringReader;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import javax.xml.parsers.DocumentBuilder;
import javax.xml.parsers.DocumentBuilderFactory;
import javax.xml.parsers.ParserConfigurationException;
import org.gradle.api.DefaultTask;
import org.gradle.api.file.ConfigurableFileCollection;
import org.gradle.api.file.RegularFileProperty;
import org.gradle.api.logging.Logger;
import org.gradle.api.tasks.InputFile;
import org.gradle.api.tasks.InputFiles;
import org.gradle.api.tasks.OutputDirectory;
import org.gradle.api.tasks.TaskAction;
import org.w3c.dom.Document;
import org.w3c.dom.Element;
import org.xml.sax.SAXException;

/**
 * Gradle task to parse OpenXR header files and generate Java classes for constants and structs.
 */

public class ParseOpenXr extends DefaultTask {

    public static List<String> STANDARD_DEFS = List.of("XR_EXTENSION_PROTOTYPES", "XR_USE_PLATFORM_ANDROID",
            "XR_USE_GRAPHICS_API_OPENGL_ES", "XR_USE_TIMESPEC", "XR_USE_GRAPHICS_API_OPENGL",
            "XR_USE_GRAPHICS_API_VULKAN", "XR_USE_PLATFORM_EGL", "XR_USE_GRAPHICS_API_D3D11",
            "XR_USE_GRAPHICS_API_D3D12");

    /**
     * These are extra handle types not defined in the headers unfortunately
     */
    private static final List<String> HANDLES_EXTRA = List.of("EGLDisplay", "EGLConfig", "EGLContext");

    private static final List<String> HAND_WRITTEN_ENUMS = List.of("EGLenum");

    /**
     * Matches simple typedef aliases: {@code typedef ExistingType NewName;}
     * (not struct/enum/union definitions, not function pointer typedefs).
     */
    private static final Pattern TYPEDEF_ALIAS_PATTERN = Pattern
            .compile("^\\s*typedef\\s+(\\w+)\\s+(\\w+)\\s*;\\s*$");

    private final ConfigurableFileCollection headerFiles = getProject().files();

    private final RegularFileProperty xrXml = getProject().getObjects().fileProperty();
    private final RegularFileProperty outputDir = getProject().getObjects().fileProperty();
    private final RegularFileProperty cOutputDir = getProject().getObjects().fileProperty();

    @InputFiles
    public ConfigurableFileCollection getHeaderFiles() {
        return headerFiles;
    }

    @InputFile
    public RegularFileProperty getXrXml() {
        return xrXml;
    }

    @OutputDirectory
    public RegularFileProperty getOutputDir() {
        return outputDir;
    }

    @OutputDirectory
    public RegularFileProperty getcOutputDir() {
        return cOutputDir;
    }

    /**
     * Parses an XML file and returns a Document object that can be traversed.
     *
     * @param xmlFile The XML file to parse
     * @return A Document object representing the parsed XML
     * @throws IOException If there is an error reading the file
     */
    private static Document parseXmlFile(Logger logger, File xmlFile) throws IOException {
        try {
            DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
            DocumentBuilder builder = factory.newDocumentBuilder();
            Document document = builder.parse(xmlFile);
            document.getDocumentElement().normalize();
            return document;
        } catch (ParserConfigurationException | SAXException e) {
            logger.error("Error parsing XML file: {}", e.getMessage());
            throw new IOException("Error parsing XML file", e);
        }
    }

    @TaskAction
    public void execute() throws IOException {
        File cOutput = cOutputDir.isPresent() ? cOutputDir.getAsFile().get() : null;
        List<File> headers = new ArrayList<>(headerFiles.getFiles());
        run(getLogger(), headers, xrXml.getAsFile().get(), outputDir.getAsFile().get(), cOutput);
    }

    /**
     * Runs the full generation pipeline. Static so it can be driven without a
     * Gradle runtime (Gradle cannot run inside the build sandbox, where JVM
     * loopback networking is intercepted).
     */
    public static void run(Logger logger, List<File> headers, File xrXmlFile, File output, File cOutput)
            throws IOException {

        // we probably should be using the xrXmlFile for everything but started using the c header file
        // try to get new stuff from xrXmlFile and migrate where possible

        TypeAliases.clear();
        EnumValues.clear();

        // Parse the XML file
        Document xrXmlDocument = parseXmlFile(logger, xrXmlFile);
        logger.lifecycle("Successfully parsed XML file: {}", xrXmlFile.getAbsolutePath());

        // Create an XML helper for traversing the document
        List<Element> types = XmlHelper.getElements(
                XmlHelper.getElement(xrXmlDocument.getDocumentElement(), "types").orElseThrow(), "type");
        Map<String, XmlStructParser.XmlStruct> xmlStructs = XmlStructParser.parseStructs(types);

        logger.lifecycle("Found XML structs: {}", xmlStructs.size());

        // Extension commands are derived from the registry itself, so core-vs-extension
        // classification can never go stale again (this replaces the old hardcoded
        // suffix list that missed META, ANDROID, ULTRALEAP, ... and misclassified
        // e.g. xrGetAudioOutputDeviceGuidOculus which ends in "Oculus", not "OCULUS").
        Set<String> extensionCommands = extractExtensionCommands(xrXmlDocument);
        logger.lifecycle("Found extension commands: {}", extensionCommands.size());

        if (cOutput != null && !cOutput.exists()) {
            cOutput.mkdirs();
        }

        if (!output.exists()) {
            output.mkdirs();
        }

        logger.lifecycle("Output directory: {}", output.getAbsolutePath());
        if (cOutput != null) {
            logger.lifecycle("Generated C output directory: {}", cOutput.getAbsolutePath());
        }

        // Parse the header files
        Map<String, ConstParser.Const> constants = new LinkedHashMap<>();
        List<StructDefinition> structs = new ArrayList<>();
        List<EnumDefinition> enums = new ArrayList<>();
        List<FunctionDefinition> functions = new ArrayList<>();
        List<String> atoms = new ArrayList<>();
        List<String> intTypedefs = new ArrayList<>();
        List<String> longTypedefs = new ArrayList<>();
        List<String> handles = new ArrayList<>(HANDLES_EXTRA);
        List<String> flags = new ArrayList<>();

        for (File header : headers) {
            logger.lifecycle("Pasring header {}", header.getAbsolutePath());
            parseHeaderFile(logger, header, constants, structs, enums, functions, atoms, intTypedefs,
                    longTypedefs, handles, flags);
        }

        Map<String, List<String>> parentToChildren = new LinkedHashMap<>();

        for (StructDefinition struct : structs) {
            XmlStructParser.XmlStruct xmlStruct = xmlStructs.get(struct.getName());
            if (xmlStruct != null) {
                xmlStruct.enrich(struct);
            } else {
                throw new RuntimeException("No XML information found for struct:" + struct.getName());
            }

            struct.getBaseHeader().ifPresent((String baseHeader) -> {
                parentToChildren.computeIfAbsent(baseHeader, (String k) -> new ArrayList<>())
                        .add(struct.getName());
            });
        }

        for (StructDefinition struct : structs) {
            if (parentToChildren.containsKey(struct.getName())) {
                struct.setChildren(parentToChildren.get(struct.getName()));
            }
        }

        // Log the parsed int and long typedefs
        logger.lifecycle("Found {} int typedefs:", intTypedefs.size());
        for (String intTypedef : intTypedefs) {
            logger.lifecycle("  {}", intTypedef);
        }

        logger.lifecycle("Found {} long typedefs:", longTypedefs.size());
        for (String longTypedef : longTypedefs) {
            logger.lifecycle("  {}", longTypedef);
        }

        // Log the parsed handles
        logger.lifecycle("Found {} handles:", handles.size());
        for (String handle : handles) {
            logger.lifecycle("  {}", handle);
        }

        // Log the parsed flags
        logger.lifecycle("Found {} flags:", flags.size());
        for (String flag : flags) {
            logger.lifecycle("  {}", flag);
        }

        // Generate XR10Constants.java
        new ConstantsGenerator(logger, constants, intTypedefs, longTypedefs).generate(output);

        // Generate enum classes
        for (EnumDefinition enumDef : enums) {
            new EnumGenerator(logger, enumDef).generate(output);
        }

        // Generate struct classes
        for (StructDefinition struct : structs) {
            new StructGenerator(logger, struct).generate(output);
        }

        // Generate handle classes
        for (String handle : handles) {
            if (!handle.equals("object")) {
                new HandleGenerator(logger, handle).generate(output);
            }
        }

        // Generate X10.java with method pairs
        new X10Generator(logger, functions).generate(output);

        // Generate C JNI implementation file
        if (cOutput != null) {
            new X10CGenerator(logger, functions, extensionCommands).generate(cOutput);
        }
    }

    /**
     * Extracts the names of all commands required by any extension in the OpenXR
     * registry. Used to classify functions as extension (resolved at runtime via
     * xrGetInstanceProcAddr) vs core (linked directly against the loader).
     * Derived from the registry so it never goes stale; exact by construction,
     * unlike the old vendor-suffix heuristic.
     */
    static Set<String> extractExtensionCommands(Document xrXmlDocument) {
        Set<String> commands = new LinkedHashSet<>();
        XmlHelper.getElement(xrXmlDocument.getDocumentElement(), "extensions")
                .ifPresent((Element extensions) -> XmlHelper.getElements(extensions, "extension")
                        .forEach((Element extension) -> XmlHelper.getElements(extension, "require")
                                .forEach((Element require) -> XmlHelper.getElements(require, "command")
                                        .forEach((Element command) -> {
                                            String name = command.getAttribute("name");
                                            if (name != null && !name.isBlank()) {
                                                commands.add(name);
                                            }
                                        }))));
        return commands;
    }

    /**
     * Extracts the names of all commands required by core API features
     * ({@code XR_VERSION_1_0}, {@code XR_VERSION_1_1}) in the registry.
     */
    static Set<String> extractCoreCommands(Document xrXmlDocument) {
        Set<String> commands = new LinkedHashSet<>();
        XmlHelper.getElements(xrXmlDocument.getDocumentElement(), "feature")
                .forEach((Element feature) -> XmlHelper.getElements(feature, "require")
                        .forEach((Element require) -> XmlHelper.getElements(require, "command")
                                .forEach((Element command) -> {
                                    String name = command.getAttribute("name");
                                    if (name != null && !name.isBlank()) {
                                        commands.add(name);
                                    }
                                })));
        return commands;
    }

    private static void parseHeaderFile(Logger logger, File headerFile,
            Map<String, ConstParser.Const> constants, List<StructDefinition> structs,
            List<EnumDefinition> enums, List<FunctionDefinition> functions, List<String> atoms,
            List<String> intTypedefs, List<String> longTypedefs, List<String> handles, List<String> flags)
            throws IOException {

        String parsedHeaderFile = IfDefParser.processIfDefs(Files.readString(headerFile.toPath()),
                STANDARD_DEFS);

        try (BufferedReader reader = new BufferedReader(new StringReader(parsedHeaderFile))) {
            String line;
            while ((line = reader.readLine()) != null) {
                // Check if we're entering an enum

                if (EnumParser.enumStartPattern.matcher(line).find()) {
                    EnumDefinition enumDef = EnumParser.parseEnum(reader, line);
                    enums.add(enumDef);
                    // Register enum values so struct array dimensions can resolve to literals
                    for (EnumDefinition.EnumValue v : enumDef.getValues()) {
                        EnumValues.register(v.getName(), v.getValue());
                    }
                }
                // Check for function declarations
                Matcher functionMatcher = FunctionParser.functionStartPattern.matcher(line);
                if (functionMatcher.find()) {

                    List<String> knownEnums = enums.stream().map(EnumDefinition::getName).toList();
                    List<String> knownStructs = structs.stream().map(StructDefinition::getName).toList();

                    FunctionDefinition functionDefinition = FunctionParser.parseFunction(reader, line,
                            knownEnums, atoms, intTypedefs, longTypedefs, handles, flags, knownStructs);

                    functions.add(functionDefinition);

                }

                // Parse #define constants
                Matcher defineMatcher = DefinePasser.definePattern.matcher(line);
                if (defineMatcher.find()) {
                    DefinePasser.parseDefine(line).ifPresent((DefinePasser.Define define) -> {
                        String name = define.constantName;
                        String value = define.constantValue;
                        constants.put(name, ConstParser.Const.fromDefine(define));
                    });
                }

                ConstParser.parseConst(line)
                        .ifPresent((ConstParser.Const newConst) -> constants.put(newConst.name, newConst));

                // Parse atom definitions
                AtomParser.parseAtom(line).ifPresent(atoms::add);

                // Parse int typedefs
                IntTypeDefPasser.parseIntTypedef(line, intTypedefs).ifPresent(intTypedefs::add);

                // Parse long typedefs
                LongTypeDefPasser.parseLongTypedef(line, longTypedefs).ifPresent(longTypedefs::add);

                // Parse handle definitions
                HandleParser.parseHandle(line).ifPresent(handles::add);

                // Parse flag definitions
                FlagsParser.parseFlags(line).ifPresent(flags::add);

                // Parse struct typedef aliases (e.g. typedef XrUuid XrUuidEXT;).
                // These are layout-identical to the canonical type; register them so
                // StructParser/FunctionParser canonicalize usages to the canonical name.
                // (int/long/flags typedefs are handled by their own parsers above.)
                Matcher aliasMatcher = TYPEDEF_ALIAS_PATTERN.matcher(line);
                if (aliasMatcher.find()) {
                    String source = aliasMatcher.group(1);
                    String alias = aliasMatcher.group(2);
                    boolean sourceIsStruct = structs.stream()
                            .anyMatch((StructDefinition s) -> s.getName().equals(source));
                    if (sourceIsStruct || TypeAliases.isAlias(source)) {
                        TypeAliases.register(alias, source);
                    }
                }

                if (StructParser.structStartPattern.matcher(line).find()) {
                    List<String> knownEnums = new ArrayList<>(enums.size() + HAND_WRITTEN_ENUMS.size());
                    knownEnums.addAll(enums.stream().map(EnumDefinition::getName).toList());
                    knownEnums.addAll(HAND_WRITTEN_ENUMS);

                    List<String> knownStructs = structs.stream().map(StructDefinition::getName).toList();

                    List<String> xrStructureTypeValues = enums.stream()
                            .filter((EnumDefinition e) -> e.getName().equals("XrStructureType"))
                            .flatMap((EnumDefinition e) -> e.getValues().stream())
                            .map(EnumDefinition.EnumValue::getName).toList();

                    structs.add(StructParser.parseStruct(reader, line, knownEnums, atoms, intTypedefs,
                            longTypedefs, handles, flags, knownStructs, xrStructureTypeValues));
                }
            }
        }
    }

}
