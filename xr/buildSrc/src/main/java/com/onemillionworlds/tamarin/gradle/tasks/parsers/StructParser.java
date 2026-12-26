package com.onemillionworlds.tamarin.gradle.tasks.parsers;

import com.onemillionworlds.tamarin.gradle.tasks.StructDefinition;
import com.onemillionworlds.tamarin.gradle.tasks.StructField;

import java.io.BufferedReader;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public class StructParser {

    public static Pattern structStartPattern = Pattern.compile("\\s*typedef\\s+struct\\s+(?:XR_MAY_ALIAS\\s+)?(\\w+)\\s*\\{");
    static Pattern structEndPattern = Pattern.compile("\\s*\\}\\s+(\\w+);");
    static Pattern fieldPattern = Pattern.compile("\\s*((?:const\\s+)?\\w+(?:\\s*\\*\\*?(?:\\s*XR_MAY_ALIAS)?)?(?:\\s+const)?)\\s+(\\w+)((?:\\s*\\[\\s*(?:XR_[A-Z_]+|\\d+)\\s*\\])*);");
    static Pattern arrayDimPattern = Pattern.compile("\\[\\s*(XR_[A-Z_]+|\\d+)\\s*\\]");

    public static StructDefinition parseStruct(BufferedReader readerOngoing, String triggeringLine, List<String> knownEnumTypes,
                                              List<String> knownAtoms, List<String> knownTypeDefInts, List<String> knownTypeDefLongs, 
                                              List<String> knownHandles, List<String> knownFlags, List<String> knownStructs,
                                              List<String> xrStructureTypeValues) throws IOException {
        Matcher structStartMatcher = structStartPattern.matcher(triggeringLine);
        if(structStartMatcher.find()){
            String currentStructName = structStartMatcher.group(1);

            String proposedXrStructureTypeEnumValue = createXrStructureTypeEnumValueForStruct(currentStructName);

            StructDefinition structDefinition = new StructDefinition(
                    currentStructName,
                    xrStructureTypeValues.contains(proposedXrStructureTypeEnumValue)
            );

            if(xrStructureTypeValues.contains(proposedXrStructureTypeEnumValue)){
                structDefinition.setXrStructureTypeEnumValue(proposedXrStructureTypeEnumValue);
            }

            while (true) {
                String nextLine = readerOngoing.readLine().replace("XR_MAY_ALIAS", "");
                if (structEndPattern.matcher(nextLine).find()) {
                    return structDefinition;
                }
                Matcher matcher = fieldPattern.matcher(nextLine);
                if(matcher.find()){
                    String type = matcher.group(1);
                    String fieldName = matcher.group(2);
                    String arrayDims = matcher.group(3); // e.g. "[9][3]", "[XR_FOO]", or ""

                    // Multi-dimensional arrays are flattened to a single element count:
                    // C lays float[9][3] out as 27 contiguous floats.
                    String arraySizeConstant = null;
                    if (arrayDims != null && !arrayDims.isBlank()) {
                        Matcher dimMatcher = arrayDimPattern.matcher(arrayDims);
                        List<String> dims = new ArrayList<>();
                        while (dimMatcher.find()) {
                            String dim = dimMatcher.group(1);
                            // A dimension may reference an enum value (e.g. XR_EYE_POSITION_COUNT_FB):
                            // resolve it to the literal so the generated code stays plain Java.
                            dims.add(EnumValues.resolveToLiteral(dim).orElse(dim));
                        }
                        if (!dims.isEmpty()) {
                            arraySizeConstant = String.join("*", dims);
                        }
                    }

                    // Check if it's const
                    boolean isConst = type.trim().startsWith("const") || type.contains(" const ");

                    // Check if it's a pointer or double pointer
                    boolean isDoublePointer = type.contains("**");
                    boolean isPointer = isDoublePointer || type.contains("*");

                    // Remove * from type
                    type = type.replace("*", "").replace("const", "").trim();

                    // Canonicalize typedef aliases (e.g. XrUuidEXT -> XrUuid)
                    type = TypeAliases.resolve(type);

                    // A double pointer is always just an opaque 8-byte address on the Java side:
                    // it must not be treated as a struct/enum buffer.
                    boolean isEnumType = knownEnumTypes.contains(type) && !isDoublePointer;
                    boolean isAtomType = knownAtoms.contains(type);
                    boolean isTypeDefInt = knownTypeDefInts.contains(type);
                    boolean isTypeDefLong = knownTypeDefLongs.contains(type);
                    boolean isHandle = knownHandles.contains(type);
                    boolean isFlag = knownFlags.contains(type);
                    boolean isStruct = knownStructs.contains(type) && !isDoublePointer;
                    boolean isSingletonStructPointer = isStruct
                            && isPointer
                            && structDefinition.findCountParameterForPointerField(fieldName).isEmpty();
                    StructField field = new StructField(type, fieldName, arraySizeConstant, isPointer, isConst, 
                                                      isEnumType, isAtomType, isTypeDefInt, isTypeDefLong, 
                                                      isHandle, isFlag, isStruct, isDoublePointer, isSingletonStructPointer);
                    structDefinition.addField(field);
                }else{
                    throw new RuntimeException("Failed to pass line " + nextLine);
                }
            }

        }else{
            throw new RuntimeException("Unexpected not a struct: " + triggeringLine);
        }
    }

    public static String createXrStructureTypeEnumValueForStruct(String structName){
        structName = structName.replace("Xr", "");

        StringBuilder result = new StringBuilder();
        boolean inAcronym = false;

        // Process the string character by character
        for (int i = 0; i < structName.length(); i++) {
            char c = structName.charAt(i);

            // Special case for OpenGL - check if we're at the start of "OpenGL"
            if (i <= structName.length() - 6 && 
                structName.substring(i, i + 6).equals("OpenGL")) {
                // If we're not at the beginning, add an underscore
                if (i > 0) {
                    result.append('_');
                }
                // Add "OPENGL" and skip the next 5 characters (we've already processed 'O')
                result.append("OPENGL");
                i += 5; // Skip "penGL"
                continue;
            }

            // Check if we're starting a new word
            if (i > 0 && Character.isUpperCase(c)) {
                // If the previous character was lowercase or this is the start of a new acronym
                if (!inAcronym || !Character.isUpperCase(structName.charAt(i-1))) {
                    result.append('_');
                    inAcronym = Character.isUpperCase(c);
                }
                // If we're in the middle of an acronym, don't add an underscore
                else {
                    // Check if this is the end of an acronym (next char is lowercase)
                    if (i < structName.length() - 1 && Character.isLowerCase(structName.charAt(i+1))) {
                        inAcronym = false;
                    }
                }
            } else {
                inAcronym = Character.isUpperCase(c);
            }

            result.append(Character.toUpperCase(c));
        }

        return "XR_TYPE_" + result;
    }

}
