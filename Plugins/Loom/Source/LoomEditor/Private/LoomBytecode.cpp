#include "LoomBytecode.h"

#include "EdGraphSchema_K2.h"
#include "LoomCooked.h"
#include "UObject/Class.h"
#include "UObject/EnumProperty.h"
#include "UObject/Script.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"

namespace LoomBytecodeReading
{
	TSharedRef<FJsonObject> Kind(const TCHAR* Name)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("kind"), Name);
		return Out;
	}

	TSharedRef<FJsonObject> KindNaming(const TCHAR* Name, const TCHAR* Key, const UObject* Named)
	{
		TSharedRef<FJsonObject> Out = Kind(Name);
		Out->SetStringField(Key, GetPathNameSafe(Named));
		return Out;
	}

	/** A whole number, written exactly however wide it is. */
	TSharedRef<FJsonValue> Whole(int64 Value)
	{
		return MakeShared<FJsonValueNumberString>(LexToString(Value));
	}

	TSharedRef<FJsonValue> WholeUnsigned(uint64 Value)
	{
		return MakeShared<FJsonValueNumberString>(LexToString(Value));
	}

	/**
	 * Reads a function's script as the VM lays it out in memory: each token's operands in order,
	 * objects and properties as pointers, names as script names, jumps as offsets in the script.
	 */
	struct FReader
	{
		const TArray<uint8>& Script;
		int32 At = 0;
		FString Error;

		explicit FReader(const TArray<uint8>& InScript) : Script(InScript) {}

		bool Has(int32 Bytes)
		{
			if (At + Bytes > Script.Num())
			{
				Error = FString::Printf(TEXT("the script ends inside a token at offset %d"), At);
				return false;
			}
			return true;
		}

		template <typename T>
		T Raw()
		{
			T Value{};
			if (Has(sizeof(T)))
			{
				FMemory::Memcpy(&Value, &Script[At], sizeof(T));
				At += sizeof(T);
			}
			return Value;
		}

		uint8 Byte() { return Raw<uint8>(); }
		uint16 Word() { return Raw<uint16>(); }
		int32 Int() { return Raw<int32>(); }
		uint32 Skip() { return Raw<CodeSkipSizeType>(); }
		template <typename T>
		T* Pointer() { return reinterpret_cast<T*>(Raw<uint64>()); }

		FString Name()
		{
			const FScriptName Name = Raw<FScriptName>();
			return ScriptNameToName(Name).ToString();
		}

		FString String8()
		{
			FString Out;
			while (Error.IsEmpty())
			{
				const ANSICHAR C = (ANSICHAR)Byte();
				if (C == 0) break;
				Out.AppendChar((TCHAR)C);
			}
			return Out;
		}

		FString String16()
		{
			FString Out;
			while (Error.IsEmpty())
			{
				const uint16 C = Word();
				if (C == 0) break;
				Out.AppendChar((TCHAR)C);
			}
			return Out;
		}

		/** A property an expression reads or sets, with the struct or function that declares it. */
		TSharedRef<FJsonObject> Variable(const FProperty* Property)
		{
			TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
			if (!Property)
			{
				Error = FString::Printf(TEXT("a variable with no property at offset %d"), At);
				return Out;
			}
			Out->SetStringField(TEXT("owner"), GetPathNameSafe(Property->GetOwnerUObject()));
			Out->SetStringField(TEXT("name"), Property->GetName());
			Out->SetObjectField(TEXT("property"), FLoomBytecode::Property(Property));
			return Out;
		}

		static TSharedRef<FJsonObject> Token(const TCHAR* Name)
		{
			TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
			Out->SetStringField(TEXT("token"), Name);
			return Out;
		}

		static TSharedRef<FJsonObject> Unsupported(const TCHAR* Engine)
		{
			TSharedRef<FJsonObject> Out = Token(TEXT("Unsupported"));
			Out->SetStringField(TEXT("engine"), Engine);
			return Out;
		}

		/** Expressions up to the token that ends them, which is read too. */
		TArray<TSharedPtr<FJsonValue>> Until(EExprToken End)
		{
			TArray<TSharedPtr<FJsonValue>> Out;
			while (Error.IsEmpty() && Has(1))
			{
				if (Script[At] == End)
				{
					++At;
					break;
				}
				Out.Add(MakeShared<FJsonValueObject>(Expr()));
			}
			return Out;
		}

		/** Pairs of expressions, as a map's entries, up to the token that ends them. */
		TArray<TSharedPtr<FJsonValue>> PairsUntil(EExprToken End)
		{
			TArray<TSharedPtr<FJsonValue>> Out;
			while (Error.IsEmpty() && Has(1))
			{
				if (Script[At] == End)
				{
					++At;
					break;
				}
				TArray<TSharedPtr<FJsonValue>> Pair{MakeShared<FJsonValueObject>(Expr())};
				Pair.Add(MakeShared<FJsonValueObject>(Expr()));
				Out.Add(MakeShared<FJsonValueArray>(Pair));
			}
			return Out;
		}

		/** A string constant inside another token, such as a text's source string. */
		FString StringExpr()
		{
			const TSharedRef<FJsonObject> Inner = Expr();
			FString Value;
			if (!Inner->TryGetStringField(TEXT("value"), Value) && Error.IsEmpty())
			{
				Error = FString::Printf(TEXT("a text whose string is not written out, near offset %d"), At);
			}
			return Value;
		}

		TSharedRef<FJsonObject> Expr()
		{
			if (!Has(1))
			{
				return Token(TEXT("Nothing"));
			}
			const int32 Start = At;
			const EExprToken Op = (EExprToken)Script[At++];
			auto With = [](TSharedRef<FJsonObject> Out, const TCHAR* Key, const TSharedRef<FJsonObject>& Value)
			{
				Out->SetObjectField(Key, Value);
				return Out;
			};
			switch (Op)
			{
			// Flow.
			case EX_Jump:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Jump"));
				Out->SetField(TEXT("to"), WholeUnsigned(Skip()));
				return Out;
			}
			case EX_JumpIfNot:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("JumpIfNot"));
				Out->SetField(TEXT("to"), WholeUnsigned(Skip()));
				return With(Out, TEXT("condition"), Expr());
			}
			case EX_PushExecutionFlow:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("PushExecutionFlow"));
				Out->SetField(TEXT("to"), WholeUnsigned(Skip()));
				return Out;
			}
			case EX_PopExecutionFlow: return Token(TEXT("PopExecutionFlow"));
			case EX_PopExecutionFlowIfNot: return With(Token(TEXT("PopExecutionFlowIfNot")), TEXT("condition"), Expr());
			case EX_ComputedJump: return With(Token(TEXT("ComputedJump")), TEXT("offset"), Expr());
			case EX_Return:
				Expr();
				return Token(TEXT("Return"));
			case EX_EndOfScript: return Token(TEXT("EndOfScript"));
			case EX_Nothing:
			case EX_Tracepoint:
			case EX_WireTracepoint:
			case EX_Breakpoint:
			case EX_DeprecatedOp4A:
				return Token(TEXT("Nothing"));
			case EX_NothingInt32:
				Int();
				return Token(TEXT("Nothing"));
			case EX_InstrumentationEvent:
				if (Byte() == EScriptInstrumentation::InlineEvent)
				{
					Raw<FScriptName>();
				}
				return Token(TEXT("Nothing"));

			// Assignment.
			case EX_Let:
				// The property is the variable's own, which the variable names too.
				Pointer<FProperty>();
				[[fallthrough]];
			case EX_LetObj:
			case EX_LetWeakObjPtr:
			case EX_LetBool:
			case EX_LetDelegate:
			case EX_LetMulticastDelegate:
			{
				TSharedRef<FJsonObject> Out = With(Token(TEXT("Let")), TEXT("variable"), Expr());
				return With(Out, TEXT("value"), Expr());
			}
			case EX_LetValueOnPersistentFrame:
			{
				TSharedRef<FJsonObject> Out = With(Token(TEXT("LetOnPersistentFrame")), TEXT("variable"), Variable(Pointer<FProperty>()));
				return With(Out, TEXT("value"), Expr());
			}
			case EX_SetArray:
			{
				TSharedRef<FJsonObject> Out = With(Token(TEXT("SetArray")), TEXT("array"), Expr());
				Out->SetArrayField(TEXT("items"), Until(EX_EndArray));
				return Out;
			}
			case EX_SetSet:
			{
				TSharedRef<FJsonObject> Out = With(Token(TEXT("SetSet")), TEXT("set"), Expr());
				Int();
				Out->SetArrayField(TEXT("items"), Until(EX_EndSet));
				return Out;
			}
			case EX_SetMap:
			{
				TSharedRef<FJsonObject> Out = With(Token(TEXT("SetMap")), TEXT("map"), Expr());
				Int();
				Out->SetArrayField(TEXT("entries"), PairsUntil(EX_EndMap));
				return Out;
			}

			// Delegates.
			case EX_BindDelegate:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("BindDelegate"));
				Out->SetStringField(TEXT("function"), Name());
				With(Out, TEXT("delegate"), Expr());
				return With(Out, TEXT("object"), Expr());
			}
			case EX_AddMulticastDelegate:
			case EX_RemoveMulticastDelegate:
			{
				TSharedRef<FJsonObject> Out = Token(Op == EX_AddMulticastDelegate ? TEXT("AddMulticastDelegate") : TEXT("RemoveMulticastDelegate"));
				With(Out, TEXT("dispatcher"), Expr());
				return With(Out, TEXT("delegate"), Expr());
			}
			case EX_ClearMulticastDelegate: return With(Token(TEXT("ClearMulticastDelegate")), TEXT("dispatcher"), Expr());
			case EX_CallMulticastDelegate:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("CallMulticastDelegate"));
				Out->SetStringField(TEXT("signature"), GetPathNameSafe(Pointer<UFunction>()));
				With(Out, TEXT("dispatcher"), Expr());
				Out->SetArrayField(TEXT("args"), Until(EX_EndFunctionParms));
				return Out;
			}

			// Calls.
			case EX_FinalFunction:
			case EX_LocalFinalFunction:
			case EX_CallMath:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Call"));
				Out->SetStringField(TEXT("function"), GetPathNameSafe(Pointer<UFunction>()));
				Out->SetArrayField(TEXT("args"), Until(EX_EndFunctionParms));
				return Out;
			}
			case EX_VirtualFunction:
			case EX_LocalVirtualFunction:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("VirtualCall"));
				Out->SetStringField(TEXT("function"), Name());
				Out->SetArrayField(TEXT("args"), Until(EX_EndFunctionParms));
				return Out;
			}

			// Places.
			case EX_LocalVariable: return With(Token(TEXT("Local")), TEXT("variable"), Variable(Pointer<FProperty>()));
			case EX_LocalOutVariable: return With(Token(TEXT("LocalOut")), TEXT("variable"), Variable(Pointer<FProperty>()));
			case EX_InstanceVariable: return With(Token(TEXT("Instance")), TEXT("variable"), Variable(Pointer<FProperty>()));
			case EX_DefaultVariable: return With(Token(TEXT("Default")), TEXT("variable"), Variable(Pointer<FProperty>()));
			case EX_ClassSparseDataVariable:
				Pointer<FProperty>();
				return Unsupported(TEXT("EX_ClassSparseDataVariable"));
			case EX_Context:
			case EX_ClassContext:
			case EX_Context_FailSilent:
			{
				TSharedRef<FJsonObject> Out = With(Token(TEXT("Context")), TEXT("object"), Expr());
				Skip();
				Pointer<FField>();
				With(Out, TEXT("member"), Expr());
				Out->SetBoolField(TEXT("fail_silent"), Op == EX_Context_FailSilent);
				return Out;
			}
			case EX_InterfaceContext: return With(Token(TEXT("InterfaceContext")), TEXT("value"), Expr());
			case EX_StructMemberContext:
			{
				TSharedRef<FJsonObject> Out = With(Token(TEXT("StructMember")), TEXT("variable"), Variable(Pointer<FProperty>()));
				return With(Out, TEXT("value"), Expr());
			}
			case EX_ArrayGetByRef:
			{
				TSharedRef<FJsonObject> Out = With(Token(TEXT("ArrayGetByRef")), TEXT("array"), Expr());
				return With(Out, TEXT("index"), Expr());
			}
			case EX_Self: return Token(TEXT("Self"));

			// Constants.
			case EX_IntConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Int"));
				Out->SetField(TEXT("value"), Whole(Int()));
				return Out;
			}
			case EX_Int64Const:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Int"));
				Out->SetField(TEXT("value"), Whole(Raw<int64>()));
				return Out;
			}
			case EX_UInt64Const:
			{
				const uint64 Value = Raw<uint64>();
				if (Value > (uint64)MAX_int64)
				{
					return Unsupported(TEXT("EX_UInt64Const above the greatest int64"));
				}
				TSharedRef<FJsonObject> Out = Token(TEXT("Int"));
				Out->SetField(TEXT("value"), Whole((int64)Value));
				return Out;
			}
			case EX_IntZero:
			case EX_IntOne:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Int"));
				Out->SetField(TEXT("value"), Whole(Op == EX_IntOne ? 1 : 0));
				return Out;
			}
			case EX_ByteConst:
			case EX_IntConstByte:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Byte"));
				Out->SetField(TEXT("value"), Whole(Byte()));
				return Out;
			}
			case EX_FloatConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Float"));
				Out->SetNumberField(TEXT("value"), Raw<float>());
				return Out;
			}
			case EX_DoubleConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Float"));
				Out->SetNumberField(TEXT("value"), Raw<double>());
				return Out;
			}
			case EX_True:
			case EX_False:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Bool"));
				Out->SetBoolField(TEXT("value"), Op == EX_True);
				return Out;
			}
			case EX_BitFieldConst:
			{
				Pointer<FProperty>();
				TSharedRef<FJsonObject> Out = Token(TEXT("BitField"));
				Out->SetBoolField(TEXT("value"), Byte() != 0);
				return Out;
			}
			case EX_StringConst:
			case EX_UnicodeStringConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("String"));
				Out->SetStringField(TEXT("value"), Op == EX_StringConst ? String8() : String16());
				return Out;
			}
			case EX_NameConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Name"));
				Out->SetStringField(TEXT("value"), Name());
				return Out;
			}
			case EX_TextConst:
			{
				// Its source string, with its key and namespace or its string table where it has them.
				TSharedRef<FJsonObject> Out = Token(TEXT("Text"));
				switch ((EBlueprintTextLiteralType)Byte())
				{
				case EBlueprintTextLiteralType::Empty:
					Out->SetStringField(TEXT("value"), FString());
					break;
				case EBlueprintTextLiteralType::LocalizedText:
				{
					TSharedRef<FJsonObject> Text = MakeShared<FJsonObject>();
					Text->SetStringField(TEXT("source"), StringExpr());
					Text->SetStringField(TEXT("key"), StringExpr());
					Text->SetStringField(TEXT("namespace"), StringExpr());
					Out->SetObjectField(TEXT("value"), Text);
					break;
				}
				case EBlueprintTextLiteralType::InvariantText:
				case EBlueprintTextLiteralType::LiteralString:
					Out->SetStringField(TEXT("value"), StringExpr());
					break;
				case EBlueprintTextLiteralType::StringTableEntry:
				{
					Pointer<UObject>();
					TSharedRef<FJsonObject> Text = MakeShared<FJsonObject>();
					Text->SetStringField(TEXT("table"), StringExpr());
					Text->SetStringField(TEXT("key"), StringExpr());
					Out->SetObjectField(TEXT("value"), Text);
					break;
				}
				default:
					Error = FString::Printf(TEXT("a text of an unknown kind at offset %d"), Start);
				}
				return Out;
			}
			case EX_ObjectConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Object"));
				Out->SetStringField(TEXT("path"), GetPathNameSafe(Pointer<UObject>()));
				return Out;
			}
			case EX_NoObject: return Token(TEXT("NoObject"));
			case EX_NoInterface: return Token(TEXT("NoInterface"));
			case EX_SoftObjectConst:
				Expr();
				return Unsupported(TEXT("EX_SoftObjectConst"));
			case EX_FieldPathConst:
				Expr();
				return Unsupported(TEXT("EX_FieldPathConst"));
			case EX_PropertyConst:
				Pointer<FProperty>();
				return Unsupported(TEXT("EX_PropertyConst"));
			case EX_StructConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("StructConst"));
				Out->SetStringField(TEXT("structure"), GetPathNameSafe(Pointer<UScriptStruct>()));
				Int();
				Out->SetArrayField(TEXT("fields"), Until(EX_EndStructConst));
				return Out;
			}
			case EX_VectorConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Vector"));
				Out->SetNumberField(TEXT("x"), Raw<double>());
				Out->SetNumberField(TEXT("y"), Raw<double>());
				Out->SetNumberField(TEXT("z"), Raw<double>());
				return Out;
			}
			case EX_Vector3fConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Vector"));
				Out->SetNumberField(TEXT("x"), Raw<float>());
				Out->SetNumberField(TEXT("y"), Raw<float>());
				Out->SetNumberField(TEXT("z"), Raw<float>());
				return Out;
			}
			case EX_RotationConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Rotator"));
				Out->SetNumberField(TEXT("pitch"), Raw<double>());
				Out->SetNumberField(TEXT("yaw"), Raw<double>());
				Out->SetNumberField(TEXT("roll"), Raw<double>());
				return Out;
			}
			case EX_TransformConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("Transform"));
				auto Doubles = [this](int32 Count)
				{
					TArray<TSharedPtr<FJsonValue>> Values;
					for (int32 I = 0; I < Count; ++I)
					{
						Values.Add(MakeShared<FJsonValueNumber>(Raw<double>()));
					}
					return Values;
				};
				Out->SetArrayField(TEXT("rotation"), Doubles(4));
				Out->SetArrayField(TEXT("translation"), Doubles(3));
				Out->SetArrayField(TEXT("scale"), Doubles(3));
				return Out;
			}
			case EX_ArrayConst:
			{
				Pointer<FProperty>();
				Int();
				TSharedRef<FJsonObject> Out = Token(TEXT("ArrayConst"));
				Out->SetArrayField(TEXT("items"), Until(EX_EndArrayConst));
				return Out;
			}
			case EX_SetConst:
			{
				Pointer<FProperty>();
				Int();
				TSharedRef<FJsonObject> Out = Token(TEXT("SetConst"));
				Out->SetArrayField(TEXT("items"), Until(EX_EndSetConst));
				return Out;
			}
			case EX_MapConst:
			{
				Pointer<FProperty>();
				Pointer<FProperty>();
				Int();
				TSharedRef<FJsonObject> Out = Token(TEXT("MapConst"));
				Out->SetArrayField(TEXT("entries"), PairsUntil(EX_EndMapConst));
				return Out;
			}
			case EX_SkipOffsetConst:
			{
				TSharedRef<FJsonObject> Out = Token(TEXT("SkipOffset"));
				Out->SetField(TEXT("to"), WholeUnsigned(Skip()));
				return Out;
			}

			// Conversions.
			case EX_Cast:
			{
				static const TCHAR* Conversions[] = {TEXT("object_to_interface"), TEXT("object_to_bool"), TEXT("interface_to_bool"), TEXT("double_to_float"), TEXT("float_to_double")};
				const uint8 Conversion = Byte();
				if (Conversion >= UE_ARRAY_COUNT(Conversions))
				{
					Expr();
					return Unsupported(TEXT("EX_Cast of an unknown kind"));
				}
				TSharedRef<FJsonObject> Out = Token(TEXT("Cast"));
				Out->SetStringField(TEXT("conversion"), Conversions[Conversion]);
				return With(Out, TEXT("value"), Expr());
			}
			case EX_DynamicCast:
			case EX_MetaCast:
			case EX_ObjToInterfaceCast:
			case EX_CrossInterfaceCast:
			case EX_InterfaceToObjCast:
			{
				const TCHAR* Name = Op == EX_DynamicCast ? TEXT("DynamicCast")
					: Op == EX_MetaCast ? TEXT("MetaCast")
					: Op == EX_ObjToInterfaceCast ? TEXT("ObjectToInterface")
					: Op == EX_CrossInterfaceCast ? TEXT("CrossInterface")
					: TEXT("InterfaceToObject");
				const bool bInterface = Op == EX_ObjToInterfaceCast || Op == EX_CrossInterfaceCast;
				TSharedRef<FJsonObject> Out = Token(Name);
				Out->SetStringField(bInterface ? TEXT("interface") : TEXT("class"), GetPathNameSafe(Pointer<UClass>()));
				return With(Out, TEXT("value"), Expr());
			}

			// Choice.
			case EX_SwitchValue:
			{
				const uint16 Cases = Word();
				Skip();
				TSharedRef<FJsonObject> Out = With(Token(TEXT("Switch")), TEXT("index"), Expr());
				TArray<TSharedPtr<FJsonValue>> Pairs;
				for (uint16 Case = 0; Case < Cases && Error.IsEmpty(); ++Case)
				{
					TArray<TSharedPtr<FJsonValue>> Pair{MakeShared<FJsonValueObject>(Expr())};
					Skip();
					Pair.Add(MakeShared<FJsonValueObject>(Expr()));
					Pairs.Add(MakeShared<FJsonValueArray>(Pair));
				}
				Out->SetArrayField(TEXT("cases"), Pairs);
				return With(Out, TEXT("default"), Expr());
			}

			// Read only to be refused, each with its operands so the script stays in step.
			case EX_Assert:
				Word();
				Byte();
				Expr();
				return Unsupported(TEXT("EX_Assert"));
			case EX_Skip:
				Skip();
				Expr();
				return Unsupported(TEXT("EX_Skip"));
			case EX_InstanceDelegate:
				Name();
				return Unsupported(TEXT("EX_InstanceDelegate"));

			default:
				// A token whose operands this reader doesn't know: nothing after it can be read.
				Error = FString::Printf(TEXT("token 0x%02X at offset %d, which loom cannot read"), (int32)Op, Start);
				return Token(TEXT("Nothing"));
			}
		}
	};
}

bool FLoomBytecode::Read(const UFunction* Function, TArray<TSharedPtr<FJsonValue>>& OutStatements, FString& OutError)
{
	LoomBytecodeReading::FReader Reader(Function->Script);
	while (Reader.At < Function->Script.Num() && Reader.Error.IsEmpty())
	{
		const int32 At = Reader.At;
		const TSharedRef<FJsonObject> Statement = Reader.Expr();
		// The offset first, as a statement is written, then the expression's own fields.
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetField(TEXT("at"), LoomBytecodeReading::Whole(At));
		for (const auto& Field : Statement->Values)
		{
			Out->SetField(FString(*Field.Key), Field.Value);
		}
		OutStatements.Add(MakeShared<FJsonValueObject>(Out));
		FString Token;
		if (Statement->TryGetStringField(TEXT("token"), Token) && Token == TEXT("EndOfScript"))
		{
			break;
		}
	}
	if (!Reader.Error.IsEmpty())
	{
		OutError = FString::Printf(TEXT("%s: %s"), *Function->GetName(), *Reader.Error);
		return false;
	}
	return true;
}

TSharedRef<FJsonObject> FLoomBytecode::Property(const FProperty* Property)
{
	TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
	Out->SetStringField(TEXT("name"), Property->GetName());
	Out->SetObjectField(TEXT("type"), Type(Property));
	if (Property->HasAnyPropertyFlags(CPF_Parm))
	{
		const TCHAR* Param = Property->HasAnyPropertyFlags(CPF_ReturnParm) ? TEXT("return")
			: Property->HasAnyPropertyFlags(CPF_ReferenceParm) ? TEXT("ref")
			: Property->HasAnyPropertyFlags(CPF_OutParm) ? TEXT("out")
			: TEXT("in");
		Out->SetStringField(TEXT("param"), Param);
		// A by-reference parameter the function may not change, the editor's Const box.
		if (Property->HasAllPropertyFlags(CPF_ReferenceParm | CPF_ConstParm) && !Property->HasAnyPropertyFlags(CPF_ReturnParm))
		{
			Out->SetBoolField(TEXT("constant"), true);
		}
		// An input's default, which the Blueprint compiler keeps in the function's metadata, read
		// with the engine's own lookup and made a value through the property, as a default is.
		const UFunction* Function = Cast<UFunction>(Property->GetOwnerStruct());
		FString Text;
		if (FCString::Strcmp(Param, TEXT("in")) == 0 && Function && UEdGraphSchema_K2::FindFunctionParameterDefaultValue(Function, Property, Text) && !Text.IsEmpty())
		{
			void* Value = FMemory::Malloc(Property->GetSize(), Property->GetMinAlignment());
			Property->InitializeValue(Value);
			if (Property->ImportText_Direct(*Text, Value, nullptr, PPF_None))
			{
				Out->SetField(TEXT("default"), FLoomCooked::Value(Property, Value));
			}
			Property->DestroyValue(Value);
			FMemory::Free(Value);
		}
	}
	if (Property->HasAnyPropertyFlags(CPF_Edit) && !Property->HasAnyPropertyFlags(CPF_DisableEditOnInstance))
	{
		Out->SetBoolField(TEXT("editable"), true);
	}
	if (Property->HasAnyPropertyFlags(CPF_ExposeOnSpawn))
	{
		Out->SetBoolField(TEXT("expose_on_spawn"), true);
	}
	if (Property->HasAnyPropertyFlags(CPF_BlueprintReadOnly))
	{
		Out->SetBoolField(TEXT("read_only"), true);
	}
	if (Property->HasAnyPropertyFlags(CPF_Transient))
	{
		Out->SetBoolField(TEXT("transient"), true);
	}
	if (Property->ArrayDim > 1)
	{
		Out->SetNumberField(TEXT("dim"), Property->ArrayDim);
	}
	return Out;
}

TSharedRef<FJsonObject> FLoomBytecode::Type(const FProperty* Property)
{
	if (CastField<FBoolProperty>(Property)) return LoomBytecodeReading::Kind(TEXT("bool"));
	if (const FByteProperty* Byte = CastField<FByteProperty>(Property))
	{
		return Byte->Enum ? LoomBytecodeReading::KindNaming(TEXT("byte"), TEXT("enumeration"), Byte->Enum) : LoomBytecodeReading::Kind(TEXT("byte"));
	}
	if (const FEnumProperty* Enum = CastField<FEnumProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("enum"), TEXT("enumeration"), Enum->GetEnum());
	if (CastField<FIntProperty>(Property)) return LoomBytecodeReading::Kind(TEXT("int"));
	if (CastField<FInt64Property>(Property)) return LoomBytecodeReading::Kind(TEXT("int64"));
	auto Sized = [](const TCHAR* Width)
	{
		TSharedRef<FJsonObject> Out = LoomBytecodeReading::Kind(TEXT("sized"));
		Out->SetStringField(TEXT("width"), Width);
		return Out;
	};
	if (CastField<FInt8Property>(Property)) return Sized(TEXT("int8"));
	if (CastField<FInt16Property>(Property)) return Sized(TEXT("int16"));
	if (CastField<FUInt16Property>(Property)) return Sized(TEXT("uint16"));
	if (CastField<FUInt32Property>(Property)) return Sized(TEXT("uint32"));
	if (CastField<FUInt64Property>(Property)) return Sized(TEXT("uint64"));
	if (CastField<FFloatProperty>(Property)) return LoomBytecodeReading::Kind(TEXT("float"));
	if (CastField<FDoubleProperty>(Property)) return LoomBytecodeReading::Kind(TEXT("double"));
	if (CastField<FStrProperty>(Property)) return LoomBytecodeReading::Kind(TEXT("string"));
	if (CastField<FNameProperty>(Property)) return LoomBytecodeReading::Kind(TEXT("name"));
	if (CastField<FTextProperty>(Property)) return LoomBytecodeReading::Kind(TEXT("text"));
	// Each kind of object reference before the one it derives from.
	if (const FClassProperty* Class = CastField<FClassProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("class"), TEXT("meta"), Class->MetaClass);
	if (const FSoftClassProperty* SoftClass = CastField<FSoftClassProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("soft_class"), TEXT("meta"), SoftClass->MetaClass);
	if (const FSoftObjectProperty* Soft = CastField<FSoftObjectProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("soft_object"), TEXT("class"), Soft->PropertyClass);
	if (const FWeakObjectProperty* Weak = CastField<FWeakObjectProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("weak_object"), TEXT("class"), Weak->PropertyClass);
	if (const FObjectProperty* Object = CastField<FObjectProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("object"), TEXT("class"), Object->PropertyClass);
	if (const FInterfaceProperty* Interface = CastField<FInterfaceProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("interface"), TEXT("class"), Interface->InterfaceClass);
	if (const FStructProperty* Struct = CastField<FStructProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("struct"), TEXT("structure"), Struct->Struct);
	if (const FArrayProperty* Array = CastField<FArrayProperty>(Property))
	{
		TSharedRef<FJsonObject> Out = LoomBytecodeReading::Kind(TEXT("array"));
		Out->SetObjectField(TEXT("item"), Type(Array->Inner));
		return Out;
	}
	if (const FSetProperty* Set = CastField<FSetProperty>(Property))
	{
		TSharedRef<FJsonObject> Out = LoomBytecodeReading::Kind(TEXT("set"));
		Out->SetObjectField(TEXT("item"), Type(Set->ElementProp));
		return Out;
	}
	if (const FMapProperty* Map = CastField<FMapProperty>(Property))
	{
		TSharedRef<FJsonObject> Out = LoomBytecodeReading::Kind(TEXT("map"));
		Out->SetObjectField(TEXT("key"), Type(Map->KeyProp));
		Out->SetObjectField(TEXT("value"), Type(Map->ValueProp));
		return Out;
	}
	if (const FDelegateProperty* Delegate = CastField<FDelegateProperty>(Property)) return LoomBytecodeReading::KindNaming(TEXT("delegate"), TEXT("signature"), Delegate->SignatureFunction);
	if (const FMulticastDelegateProperty* Dispatcher = CastField<FMulticastDelegateProperty>(Property))
	{
		return LoomBytecodeReading::KindNaming(TEXT("dispatcher"), TEXT("signature"), Dispatcher->SignatureFunction);
	}
	TSharedRef<FJsonObject> Out = LoomBytecodeReading::Kind(TEXT("other"));
	Out->SetStringField(TEXT("engine"), Property->GetClass()->GetName());
	return Out;
}
