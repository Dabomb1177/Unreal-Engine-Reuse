#include "Core/BlackBoxScan.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace reuse::blackbox
{
namespace
{
/** Where a value comes from when it is not a field: negative slots. */
enum : int { NoSlot = -1, SlotTime = -2, SlotType = -3, SlotEntity = -4, SlotKind = -5, SlotName = -6, SlotId = -7,
	SlotCause = -8, SlotWeight = -9, SlotSource = -10, SlotChoice = -11, SlotScore = -12, SlotMargin = -13, SlotRunnerUp = -14 };

struct BuiltIn
{
	std::string_view Name;
	int Slot;
	std::uint32_t Class;
	bool bDecision;
};
constexpr BuiltIn BuiltIns[] = {{"time", SlotTime, ClassNumber, false}, {"type", SlotType, ClassText, false},
	{"entity", SlotEntity, ClassEntity, false}, {"kind", SlotKind, ClassText, false}, {"name", SlotName, ClassText, false},
	{"id", SlotId, ClassEvent, false}, {"cause", SlotCause, ClassEvent, false}, {"weight", SlotWeight, ClassNumber, false},
	{"source", SlotSource, ClassText, false}, {"choice", SlotChoice, ClassText, true}, {"score", SlotScore, ClassNumber, true},
	{"margin", SlotMargin, ClassNumber, true}, {"runner_up", SlotRunnerUp, ClassText, true}};

std::uint32_t ClassOf(Kind K)
{
	switch (K)
	{
	case Kind::Int: case Kind::Float: return ClassNumber;
	case Kind::Text: return ClassText;
	case Kind::Bool: return ClassBool;
	case Kind::Entity: return ClassEntity;
	case Kind::Event: return ClassEvent;
	case Kind::Position: return ClassPosition;
	default: return 0;
	}
}

std::uint32_t ClassOfPart(std::uint32_t Whole, const std::string& Part)
{
	if (Part.empty())
	{
		return Whole;
	}
	const bool bAxis = Part.size() == 1;
	return bAxis ? (Whole == ClassPosition ? ClassNumber : 0u) : (Whole == ClassEntity ? ClassText : 0u);
}

std::string Describe(std::uint32_t Classes)
{
	static constexpr const char* Names[] = {"a number", "text", "true or false", "an entity", "an event", "a position"};
	std::string Result;
	for (std::size_t I = 0; I < std::size(Names); ++I)
	{
		if (Classes >> I & 1)
		{
			Result += (Result.empty() ? "" : " or ") + std::string(Names[I]);
		}
	}
	return Result;
}

/** Whether some value of the first classes can be compared this way with some value of the second. */
bool Comparable(Comparison How, std::uint32_t A, std::uint32_t B)
{
	if (How == Comparison::Contains)
	{
		return (A & (ClassText | ClassEntity)) && (B & ClassText);
	}
	if (How != Comparison::Equal && How != Comparison::NotEqual)
	{
		return A & B & (ClassNumber | ClassText);
	}
	const auto Pair = [&](std::uint32_t X, std::uint32_t Y) { return ((A & X) && (B & Y)) || ((A & Y) && (B & X)); };
	return (A & B) || Pair(ClassEntity, ClassNumber | ClassText | ClassEvent) || Pair(ClassEvent, ClassNumber);
}

void Merge(Intervals& Of)
{
	std::sort(Of.begin(), Of.end());
	std::size_t Kept = 0;
	for (const auto& Next : Of)
	{
		if (Kept && Next.first <= Of[Kept - 1].second)
		{
			Of[Kept - 1].second = std::max(Of[Kept - 1].second, Next.second);
		}
		else
		{
			Of[Kept++] = Next;
		}
	}
	Of.resize(Kept);
}

/** Whether any of the intervals has a moment between First and Last. */
bool Touches(const Intervals& In, TimeUs First, TimeUs Last)
{
	const auto Next = std::lower_bound(In.begin(), In.end(), First, [](const auto& I, TimeUs T) { return I.second < T; });
	return Next != In.end() && Next->first <= Last;
}
}

const OptionRead* RunnerUp(const Row& At)
{
	const OptionRead* Best = nullptr;
	for (std::uint32_t I = 0; I < At.Event->Options; ++I)
	{
		const OptionRead& O = At.Choice(I);
		if (std::int32_t(I) != At.Event->Chosen && O.Score.Type == Kind::Float && (!Best || O.Score.Float > Best->Score.Float))
		{
			Best = &O;
		}
	}
	return Best;
}

bool IsNumber(const Value& V) { return V.Type == Kind::Int || V.Type == Kind::Float; }
double AsNumber(const Value& V) { return V.Type == Kind::Float ? V.Float : double(V.Int); }

int Order(const Value& A, const Value& B)
{
	const auto Rank = [](const Value& V) { return V.Type == Kind::None ? 0u : ClassOf(V.Type); };
	const auto Three = [](const auto& X, const auto& Y) { return X < Y ? -1 : Y < X ? 1 : 0; };
	if (Rank(A) != Rank(B) || Rank(A) == 0)
	{
		return Three(Rank(A), Rank(B));
	}
	switch (A.Type)
	{
	case Kind::Text: return Three(A.Text, B.Text);
	case Kind::Position: return Three(A.Tenths, B.Tenths);
	case Kind::Int:
	case Kind::Float:
		return A.Type == Kind::Int && B.Type == Kind::Int ? Three(A.Int, B.Int) : Three(AsNumber(A), AsNumber(B));
	default: return Three(std::uint64_t(A.Int), std::uint64_t(B.Int));
	}
}

bool TakesPart(const Row& At, const std::vector<EntityId>& SortedEntities)
{
	const auto Known = [&](EntityId Id) { return std::binary_search(SortedEntities.begin(), SortedEntities.end(), Id); };
	if (At.Event->Entity && Known(At.Event->Entity))
	{
		return true;
	}
	for (std::size_t I = At.Event->FirstValue; I < At.Chunk->Values.size(); ++I)
	{
		const Value& V = At.Chunk->Values[I];
		const bool bNextEvent = At.Event + 1 < At.Chunk->Events.data() + At.Chunk->Events.size() && I >= (At.Event + 1)->FirstValue;
		if (bNextEvent)
		{
			break;
		}
		if (V.Type == Kind::Entity && Known(EntityId(V.Int)))
		{
			return true;
		}
	}
	return false;
}

Scanner::Scanner(Recording& InFrom) : From(InFrom)
{
	std::map<std::string, int> Counts;
	for (const Part& P : From.Parts)
	{
		const std::string Role = P.Role.empty() ? "recording" : P.Role;
		const int Number = ++Counts[Role];
		Sources.push_back(Number == 1 ? Role : Role + "_" + std::to_string(Number));
	}
}

void Scanner::Fail(std::string Message, int At, std::string Hint)
{
	if (!Error)
	{
		Error = {std::move(Message), At, std::move(Hint)};
	}
}

bool Scanner::ResolveTypes(const Selection& Wanted, Plan& Into, bool bLenient)
{
	std::vector<std::string> Names;
	for (const Schema& Type : From.Types)
	{
		if (!Type.Name.starts_with("bb_") && std::find(Names.begin(), Names.end(), Type.Name) == Names.end())
		{
			Names.push_back(Type.Name);
		}
	}
	const std::vector<Schema>& Types = From.Types;
	Into.Selected.assign(Types.size(), 0);
	for (std::size_t T = 0; T < Types.size(); ++T)
	{
		Into.Selected[T] = Wanted.bAll && !Types[T].Name.starts_with("bb_");
	}
	const auto Mark = [&](const std::vector<NamedAt>& List, char With)
	{
		for (const NamedAt& Name : List)
		{
			bool bFound = false;
			for (std::size_t T = 0; T < Types.size(); ++T)
			{
				if (SameText(Types[T].Name, Name.Text))
				{
					Into.Selected[T] = With;
					bFound = true;
				}
			}
			if (!bFound && SameText(Name.Text, "important"))
			{
				for (std::size_t T = 0; T < Types.size(); ++T)
				{
					if (Types[T].Keep == Lane::Main && !Types[T].Name.starts_with("bb_"))
					{
						Into.Selected[T] = With;
					}
				}
			}
			else if (!bFound && !bLenient)
			{
				const std::string Known = Suggest(Name.Text, Names);
				Fail("there is no event type '" + Name.Text + "' in this recording", Name.At,
					Known.empty() ? "`types` lists the event types" : "did you mean '" + Known + "'?");
			}
		}
	};
	Mark(Wanted.Types, 1);
	Mark(Wanted.Except, 0);
	return !Error;
}

bool Scanner::ResolveEntities(const EntityQuestion& Wanted, std::vector<EntityId>& Into)
{
	if (Wanted.Id)
	{
		const auto Named = From.Entities.find(*Wanted.Id);
		const bool bKnown = Named != From.Entities.end() || std::any_of(From.Chunks.begin(), From.Chunks.end(), [&](const ChunkRead& C)
		{
			return std::binary_search(C.Contents.Entities.begin(), C.Contents.Entities.end(), *Wanted.Id);
		});
		const std::string TypeName = Named != From.Entities.end() ? std::string(Named->second.TypeName) : "thing without a name";
		if (!bKnown)
		{
			Fail("there is no entity " + IdText(*Wanted.Id), Wanted.At, "`entities` lists them");
		}
		else if (SameText(Wanted.Name, "same"))
		{
			const auto Found = From.CopiesOf.find(*Wanted.Id);
			if (Found != From.CopiesOf.end())
			{
				Into = From.Copies[Found->second];
				return true;
			}
			Fail("nothing else is known to be the same as entity " + IdText(*Wanted.Id), Wanted.At,
				"clients note what the server calls the replicated actors that both track; open the recordings of both sides together");
		}
		else if (LowerCase(TypeName).find(LowerCase(Wanted.Name)) == std::string::npos) // "zombie 41" may be a ZombieCharacter
		{
			Fail("entity " + IdText(*Wanted.Id) + " is a " + TypeName + ", not a " + Wanted.Name, Wanted.At);
		}
		Into = {*Wanted.Id};
		return !Error;
	}
	std::vector<std::string> Names;
	std::unordered_set<std::string> Seen;
	for (const auto& [Id, Entity] : From.Entities)
	{
		if (SameText(Entity.TypeName, Wanted.Name) || SameText(Entity.Name, Wanted.Name))
		{
			Into.push_back(Id);
		}
		for (const std::string_view Name : {Entity.TypeName, Entity.Name})
		{
			if (Seen.insert(std::string(Name)).second)
			{
				Names.emplace_back(Name);
			}
		}
	}
	if (Into.empty())
	{
		std::string Known = Suggest(Wanted.Name, Names);
		for (std::size_t N = 0; N < Names.size() && Known.empty(); ++N)
		{
			Known = LowerCase(Names[N]).find(LowerCase(Wanted.Name)) != std::string::npos ? Names[N] : Known;
		}
		Fail("no entity or kind is called '" + Wanted.Name + "'", Wanted.At,
			Known.empty() ? "`entities` lists them" : "did you mean '" + Known + "'?");
	}
	return !Error;
}

bool Scanner::ResolveField(Operand& Of, const std::vector<char>& Among)
{
	const std::vector<Schema>& Types = From.Types;
	Of.Slots.assign(Types.size(), NoSlot);
	std::uint32_t Whole = 0;
	std::vector<std::string> Known;
	const auto Offer = [&](std::string_view Name)
	{
		if (std::find(Known.begin(), Known.end(), Name) == Known.end())
		{
			Known.emplace_back(Name);
		}
	};
	for (std::size_t T = 0; T < Types.size(); ++T)
	{
		if (!Among[T])
		{
			continue;
		}
		const std::vector<Field>& Fields = Types[T].Fields;
		for (const BuiltIn& B : BuiltIns)
		{
			if ((!B.bDecision || Types[T].bDecision) && SameText(B.Name, Of.FieldName))
			{
				Of.Slots[T] = B.Slot;
				Whole |= B.Class;
				Of.Classes |= ClassOfPart(B.Class, Of.PartName);
			}
		}
		for (std::size_t F = 0; F < Fields.size(); ++F)
		{
			Offer(Fields[F].Name);
			if (Of.Slots[T] == NoSlot && SameText(Fields[F].Name, Of.FieldName))
			{
				Of.Slots[T] = int(F);
				Whole |= ClassOf(Fields[F].Type);
				Of.Classes |= ClassOfPart(ClassOf(Fields[F].Type), Of.PartName);
			}
		}
	}
	if (!Whole)
	{
		const std::size_t OwnFields = Known.size();
		for (const BuiltIn& B : BuiltIns)
		{
			Offer(B.Name);
		}
		const std::string Meant = Suggest(Of.FieldName, Known);
		std::string List;
		for (std::size_t I = 0; I < std::min<std::size_t>(OwnFields, 20); ++I)
		{
			List += (I ? ", " : "fields: ") + Known[I];
		}
		Fail("these events have no field '" + Of.FieldName + "'", Of.At,
			Meant.empty() ? List + (OwnFields ? ". " : "") + "Write text in quotes" : "did you mean '" + Meant + "'? Write text in quotes");
	}
	else if (!Of.Classes)
	{
		Fail("'" + Of.FieldName + "' is " + Describe(Whole) + " and has no part '" + Of.PartName + "'", Of.At);
	}
	return !Error;
}

bool Scanner::Resolve(Operand& Of, Plan& Into)
{
	switch (Of.Is)
	{
	case Operand::What::Constant:
		Of.Classes = ClassOf(Of.Constant.Type);
		return true;
	case Operand::What::Bucket:
		Of.Classes = ClassNumber;
		return true;
	case Operand::What::Field:
		return ResolveField(Of, Into.Selected);
	default:
		break;
	}
	Plan Other;
	Selection Wanted;
	Wanted.Types.push_back({Of.TypeName, Of.At});
	if (!ResolveTypes(Wanted, Other, false) || !ResolveField(Of, Other.Selected))
	{
		return false;
	}
	Of.Context = Into.Contexts.size();
	Plan::Context& Context = Into.Contexts.emplace_back();
	Context.Slots = Of.Slots;
	Context.PartName = Of.PartName;
	Context.bOwn = Of.Is == Operand::What::Own;
	return true;
}

bool Scanner::Resolve(Expression& Of, Plan& Into)
{
	for (Expression& Inner : Of.Parts)
	{
		if (!Resolve(Inner, Into))
		{
			return false;
		}
	}
	for (Operand& O : Of.Operands)
	{
		if (!Resolve(O, Into))
		{
			return false;
		}
	}
	const auto Describes = [](const Operand& O) { return "'" + O.Label + "' (" + Describe(O.Classes) + ")"; };
	if (Of.Is == Expression::What::Test && !(Of.Operands[0].Classes & ClassBool))
	{
		Fail(Describes(Of.Operands[0]) + " is not true or false by itself", Of.At, "compare it with something");
	}
	for (std::size_t I = 1; I < Of.Operands.size() && !Error; ++I)
	{
		if (!Comparable(Of.How, Of.Operands[0].Classes, Of.Operands[I].Classes))
		{
			Fail("cannot compare " + Describes(Of.Operands[0]) + " with " + Describes(Of.Operands[I]) + " this way", Of.At);
		}
	}
	return !Error;
}

FoundEvent Scanner::ResolveOne(const Reference& Wanted)
{
	EventId Id = Wanted.Id;
	if (Wanted.Is != Reference::What::Id)
	{
		Plan Events;
		if (!Resolve(Wanted.Events[0], Events))
		{
			return {};
		}
		std::size_t Count = 0;
		Visit(Events, [&](const Row& At)
		{
			Id = At.Event->Id;
			++Count;
			return Wanted.Is != Reference::What::First;
		});
		if (Count == 0)
		{
			Fail("no event matches", Wanted.At);
		}
		else if (Count > 1 && Wanted.Is == Reference::What::All)
		{
			Fail(std::to_string(Count) + " events match, but this needs one", Wanted.At, "write first or last before the event type");
		}
	}
	const FoundEvent Found = Error ? FoundEvent() : Find(Id);
	if (!Found)
	{
		Fail("event " + IdText(Wanted.Id) + " is not in this recording", Wanted.At, "it may have been sampled out, lost, or deleted with old files");
	}
	return Found;
}

bool Scanner::ResolveNear(const Within& Wanted, Plan& Into)
{
	const TimeUs Width = ToTime(Wanted.Seconds);
	const TimeUs Before = Wanted.Is == Within::What::After ? 0 : Width, After = Wanted.Is == Within::What::Before ? 0 : Width;
	const auto Add = [&](const EventRead& E)
	{
		Into.Near[Wanted.bSameEntity ? E.Entity : 0].push_back({E.Time - Before, E.Time + After});
	};
	if (Wanted.Of.Is == Reference::What::All)
	{
		Plan Events;
		if (!Resolve(Wanted.Of.Events[0], Events))
		{
			return false;
		}
		Visit(Events, [&](const Row& At) { Add(*At.Event); return true; });
		if (Into.Near.empty())
		{
			Fail("no event matches", Wanted.Of.At);
		}
	}
	else if (const FoundEvent Found = ResolveOne(Wanted.Of))
	{
		Add(*Found.Get().Event);
	}
	for (auto& [Entity, List] : Into.Near)
	{
		Merge(List);
	}
	Into.bNear = true;
	Into.bNearSameEntity = Wanted.bSameEntity;
	return !Error;
}

bool Scanner::Resolve(const Selection& Wanted, Plan& Into, bool bLenient)
{
	if (!ResolveTypes(Wanted, Into, bLenient))
	{
		return false;
	}
	if (Wanted.Last && (Wanted.From || Wanted.To))
	{
		Fail("'last' cannot be combined with 'from' or 'to'", Wanted.TimeAt);
		return false;
	}
	Into.From = Wanted.From ? ToTime(*Wanted.From) : Wanted.Last ? From.Last - ToTime(*Wanted.Last) : From.First;
	Into.To = Wanted.To ? ToTime(*Wanted.To) : From.Last;
	if (Wanted.From && Wanted.To && Into.From > Into.To)
	{
		Fail("'from' is after 'to'", Wanted.TimeAt);
		return false;
	}
	if (Wanted.For && !ResolveEntities(*Wanted.For, Into.Who.emplace()))
	{
		return false;
	}
	if (Wanted.Near && !ResolveNear(*Wanted.Near, Into))
	{
		return false;
	}
	if (Wanted.Where)
	{
		const bool bNothing = std::none_of(Into.Selected.begin(), Into.Selected.end(), [](char S) { return S != 0; });
		Into.Where = Wanted.Where;
		if (!bNothing && !Resolve(*Into.Where, Into))
		{
			return false;
		}
	}
	return true;
}

Value Scanner::Slot(int Where, const Row& At, const std::string& PartName) const
{
	const EventRead& E = *At.Event;
	const auto EntityPart = [&](EntityId Id, bool bKind)
	{
		const auto Found = From.Entities.find(Id);
		return Found == From.Entities.end() ? Value() : Value::OfText(bKind ? Found->second.TypeName : Found->second.Name);
	};
	Value V;
	switch (Where)
	{
	case NoSlot: return {};
	case SlotTime: return Value::OfFloat(double(E.Time) / 1e6);
	case SlotType: return Value::OfText(From.Types[E.Type].Name);
	case SlotEntity: V = E.Entity ? Value::OfEntity(E.Entity) : Value(); break;
	case SlotKind: return EntityPart(E.Entity, true);
	case SlotName: return EntityPart(E.Entity, false);
	case SlotId: return Value::OfEvent(E.Id);
	case SlotCause: return E.Cause ? Value::OfEvent(E.Cause) : Value();
	case SlotWeight: return Value::OfInt(std::int64_t(1) << E.Shift);
	case SlotSource: return Value::OfText(Sources[std::size_t(E.Id >> PartShift)]);
	case SlotChoice: return E.Chosen >= 0 ? Value::OfText(At.Choice(std::size_t(E.Chosen)).Name) : Value();
	case SlotScore: return E.Chosen >= 0 ? At.Choice(std::size_t(E.Chosen)).Score : Value();
	case SlotMargin:
	case SlotRunnerUp:
	{
		const OptionRead* Second = RunnerUp(At);
		if (Where == SlotRunnerUp)
		{
			return Second ? Value::OfText(Second->Name) : Value();
		}
		const Value Score = Slot(SlotScore, At, {});
		return Second && Score.Type == Kind::Float ? Value::OfFloat(Score.Float - Second->Score.Float) : Value();
	}
	default: V = At.Field(std::size_t(Where)); break;
	}
	if (PartName.empty() || V.Type == Kind::None)
	{
		return V;
	}
	if (V.Type == Kind::Position && PartName.size() == 1)
	{
		return Value::OfFloat(V.Tenths[std::size_t(PartName[0] - 'x')] / 10.0);
	}
	return V.Type == Kind::Entity && PartName.size() > 1 ? EntityPart(EntityId(V.Int), PartName == "kind") : Value();
}

Value Scanner::Evaluate(const Operand& Of, const Row& At, const Plan& With) const
{
	switch (Of.Is)
	{
	case Operand::What::Constant:
		return Of.Constant.Type == Kind::Text ? Value::OfText(Of.Text) : Of.Constant;
	case Operand::What::Field:
		return Slot(Of.Slots[At.Event->Type], At, Of.PartName);
	case Operand::What::Bucket:
	{
		const TimeUs Width = std::max<TimeUs>(1, ToTime(Of.Width)), Time = At.Event->Time;
		const TimeUs Number = Time >= 0 ? Time / Width : -((-Time + Width - 1) / Width);
		return Value::OfFloat(double(Number * Width) / 1e6);
	}
	default:
		break;
	}
	const Plan::Context& Context = With.Contexts[Of.Context];
	if (!Context.bOwn)
	{
		return Context.Latest;
	}
	const auto Found = Context.ByEntity.find(At.Event->Entity);
	return Found == Context.ByEntity.end() || !At.Event->Entity ? Value() : Found->second;
}

bool Scanner::Compare(Comparison How, const Value& InA, const Value& InB) const
{
	if (InA.Type == Kind::None || InB.Type == Kind::None)
	{
		return false;
	}
	const auto NameIfText = [&](const Value& V, const Value& Other)
	{
		if (V.Type != Kind::Entity || Other.Type != Kind::Text)
		{
			return V;
		}
		const auto Found = From.Entities.find(EntityId(V.Int));
		return Found == From.Entities.end() ? Value() : Value::OfText(Found->second.Name);
	};
	const Value A = NameIfText(InA, InB), B = NameIfText(InB, InA);
	int Result = 0;
	if (A.Type == Kind::Text && B.Type == Kind::Text)
	{
		const std::string X = LowerCase(A.Text), Y = LowerCase(B.Text);
		if (How == Comparison::Contains)
		{
			return X.find(Y) != X.npos;
		}
		Result = X.compare(Y);
	}
	else if (IsNumber(A) && IsNumber(B))
	{
		Result = Order(A, B);
	}
	else
	{
		// Ids compare with whole numbers and with each other; everything else only with its own kind.
		const auto Whole = [](const Value& V) { return V.Type == Kind::Int || V.Type == Kind::Entity || V.Type == Kind::Event; };
		if (A.Type == Kind::Position && B.Type == Kind::Position)
		{
			Result = A.Tenths == B.Tenths ? 0 : 1;
		}
		else if ((Whole(A) && Whole(B)) || (A.Type == Kind::Bool && B.Type == Kind::Bool))
		{
			Result = A.Int == B.Int ? 0 : 1;
		}
		else
		{
			return How == Comparison::NotEqual;
		}
		return How == Comparison::Equal ? Result == 0 : How == Comparison::NotEqual && Result != 0;
	}
	switch (How)
	{
	case Comparison::Equal: return Result == 0;
	case Comparison::NotEqual: return Result != 0;
	case Comparison::Less: return Result < 0;
	case Comparison::LessEqual: return Result <= 0;
	case Comparison::Greater: return Result > 0;
	case Comparison::GreaterEqual: return Result >= 0;
	default: return false;
	}
}

bool Scanner::Test(const Expression& Of, const Row& At, const Plan& With) const
{
	switch (Of.Is)
	{
	case Expression::What::And:
		return std::all_of(Of.Parts.begin(), Of.Parts.end(), [&](const Expression& P) { return Test(P, At, With); });
	case Expression::What::Or:
		return std::any_of(Of.Parts.begin(), Of.Parts.end(), [&](const Expression& P) { return Test(P, At, With); });
	case Expression::What::Not:
		return !Test(Of.Parts[0], At, With);
	default:
		break;
	}
	const Value First = Evaluate(Of.Operands[0], At, With);
	switch (Of.Is)
	{
	case Expression::What::Has: return First.Type != Kind::None;
	case Expression::What::Test: return First.Type == Kind::Bool && First.Int != 0;
	case Expression::What::Compare: return Compare(Of.How, First, Evaluate(Of.Operands[1], At, With));
	default:
		return std::any_of(Of.Operands.begin() + 1, Of.Operands.end(),
			[&](const Operand& O) { return Compare(Comparison::Equal, First, Evaluate(O, At, With)); });
	}
}

/** Everything but the time and "where", which needs the events before this one. */
bool Scanner::Passes(const Row& At, const Plan& With) const
{
	const EventRead& E = *At.Event;
	if (With.bNear)
	{
		const auto List = With.Near.find(With.bNearSameEntity ? E.Entity : 0);
		if (List == With.Near.end() || !Touches(List->second, E.Time, E.Time))
		{
			return false;
		}
	}
	return !With.Who || TakesPart(At, *With.Who);
}

void Scanner::Visit(Plan& Of, const std::function<bool(const Row&)>& Use)
{
	std::vector<char> InContext(From.Types.size(), 0);
	for (Plan::Context& Context : Of.Contexts)
	{
		Context.Latest = Value();
		Context.ByEntity.clear();
		for (std::size_t T = 0; T < InContext.size(); ++T)
		{
			InContext[T] |= Context.Slots[T] != NoSlot;
		}
	}
	const auto Needed = [&](const ChunkRead& C)
	{
		if (C.First > Of.To)
		{
			return false;
		}
		bool bSelected = false;
		for (const std::uint32_t T : C.Types)
		{
			if (InContext[T])
			{
				return true;
			}
			bSelected |= Of.Selected[T] != 0;
		}
		const auto Near = [&](const auto& List) { return Touches(List.second, C.First, C.Last); };
		const auto Mentions = [&](EntityId Id) { return std::binary_search(C.Contents.Entities.begin(), C.Contents.Entities.end(), Id); };
		return bSelected && C.Last >= Of.From && (!Of.bNear || std::any_of(Of.Near.begin(), Of.Near.end(), Near))
			&& (!Of.Who || std::any_of(Of.Who->begin(), Of.Who->end(), Mentions));
	};
	std::vector<std::size_t> Wanted;
	for (std::size_t C = 0; C < From.Chunks.size(); ++C)
	{
		if (Needed(From.Chunks[C]))
		{
			Wanted.push_back(C);
		}
	}

	// Chunks overlap in time, because threads and lanes fill them side by side. The heap holds the chunks
	// being read, with the one that has the earliest next event in front.
	struct Reading
	{
		std::shared_ptr<const DecodedChunk> Chunk;
		std::size_t Next = 0;
		bool bSelected = false;

		const EventRead& Event() const { return Chunk->Events[Next]; }
	};
	std::vector<Reading> Heap;
	const auto Later = [](const Reading& A, const Reading& B)
	{
		const EventRead &X = A.Event(), &Y = B.Event();
		return X.Time != Y.Time ? X.Time > Y.Time : X.Id > Y.Id;
	};
	const auto Seek = [&](Reading& R)
	{
		for (; R.Next < R.Chunk->Events.size(); ++R.Next)
		{
			const EventRead& E = R.Event();
			R.bSelected = Of.Selected[E.Type] && E.Time >= Of.From;
			if (E.Time <= Of.To && (R.bSelected || InContext[E.Type]))
			{
				return true;
			}
		}
		return false;
	};
	std::size_t Unread = 0;
	const auto NextFirst = [&] { return Unread < Wanted.size() ? From.Chunks[Wanted[Unread]].First : std::numeric_limits<TimeUs>::max(); };
	while (true)
	{
		while (Unread < Wanted.size() && (Heap.empty() || NextFirst() <= Heap.front().Event().Time))
		{
			const auto Chunk = std::make_shared<DecodedChunk>();
			++ChunksRead;
			From.Decode(From.Chunks[Wanted[Unread++]], *Chunk);
			if (Reading New{Chunk}; Seek(New))
			{
				Heap.push_back(std::move(New));
				std::push_heap(Heap.begin(), Heap.end(), Later);
			}
		}
		if (Heap.empty())
		{
			return;
		}
		std::pop_heap(Heap.begin(), Heap.end(), Later);
		Reading& Now = Heap.back();
		const TimeUs Until = Heap.size() > 1 ? std::min(NextFirst(), Heap.front().Event().Time) : NextFirst();
		bool bMore = true;
		do
		{
			const Row At{&Now.Event(), Now.Chunk.get()};
			for (std::size_t C = 0; InContext[At.Event->Type] && C < Of.Contexts.size(); ++C)
			{
				Plan::Context& Context = Of.Contexts[C];
				const Value V = Slot(Context.Slots[At.Event->Type], At, Context.PartName);
				if (V.Type != Kind::None)
				{
					(Context.bOwn ? Context.ByEntity[At.Event->Entity] : Context.Latest) = V;
				}
			}
			if (Now.bSelected && Passes(At, Of) && (!Of.Where || Test(*Of.Where, At, Of)) && !Use(At))
			{
				return;
			}
			++Now.Next;
			bMore = Seek(Now);
		} while (bMore && Now.Event().Time < Until);
		if (bMore)
		{
			std::push_heap(Heap.begin(), Heap.end(), Later);
		}
		else
		{
			Heap.pop_back();
		}
	}
}

FoundEvent Scanner::Find(EventId Id)
{
	for (std::size_t C = 0; C < From.Chunks.size(); ++C)
	{
		if (Id < From.Chunks[C].Contents.FirstId || Id > From.Chunks[C].Contents.LastId)
		{
			continue;
		}
		const auto Known = std::find_if(Recent.begin(), Recent.end(), [&](const auto& R) { return R.first == C; });
		std::shared_ptr<const DecodedChunk> Chunk = Known != Recent.end() ? Known->second : nullptr;
		if (!Chunk)
		{
			const auto New = std::make_shared<DecodedChunk>();
			From.Decode(From.Chunks[C], *New);
			Chunk = New;
			if (Recent.size() >= 16)
			{
				Recent.erase(Recent.begin());
			}
			Recent.emplace_back(C, Chunk);
		}
		for (std::size_t E = 0; E < Chunk->Events.size(); ++E)
		{
			if (Chunk->Events[E].Id == Id)
			{
				return {Chunk, E};
			}
		}
	}
	return {};
}

std::string Scanner::IdText(std::uint64_t Id)
{
	const std::uint64_t PartNumber = Id >> PartShift;
	return (PartNumber ? std::to_string(PartNumber + 1) + "/" : "") + std::to_string(Id & MaxEntityId);
}

void Scanner::WriteId(Json& Out, std::uint64_t Id) const
{
	Id >> PartShift ? Out.String(IdText(Id)) : Out.Number(Id);
}

void Scanner::WriteEntity(Json& Out, EntityId Id, bool bCopies) const
{
	Out.Open('{').Key("id");
	WriteId(Out, Id);
	if (const auto Found = From.Entities.find(Id); Found != From.Entities.end())
	{
		Out.Key("kind").String(Found->second.TypeName).Key("name").String(Found->second.Name);
	}
	if (const auto Found = From.CopiesOf.find(Id); bCopies && Found != From.CopiesOf.end())
	{
		const std::vector<EntityId>& Copies = From.Copies[Found->second];
		Out.Key("same_as").Open('[');
		for (std::size_t I = 0; I < std::min<std::size_t>(20, Copies.size()); ++I)
		{
			if (Copies[I] != Id)
			{
				WriteId(Out, Copies[I]);
			}
		}
		Out.Close(']');
	}
	Out.Close('}');
}

void Scanner::WriteValue(Json& Out, const Value& V) const
{
	switch (V.Type)
	{
	case Kind::Int: Out.Number(V.Int); break;
	case Kind::Float: Out.Number(V.Float); break;
	case Kind::Bool: Out.Bool(V.Int != 0); break;
	case Kind::Text: Out.String(V.Text); break;
	case Kind::Entity: WriteEntity(Out, EntityId(V.Int)); break;
	case Kind::Event: WriteId(Out, EventId(V.Int)); break;
	case Kind::Position:
		Out.Open('[');
		for (const std::int32_t Tenths : V.Tenths)
		{
			Out.Number(Tenths / 10.0);
		}
		Out.Close(']');
		break;
	default: Out.Null(); break;
	}
}

void Scanner::WriteEvent(Json& Out, const Row& At) const
{
	const EventRead& E = *At.Event;
	const Schema& Type = From.Types[E.Type];
	Out.Open('{').Key("id");
	WriteId(Out, E.Id);
	Out.Key("at").String(Clock(E.Time)).Key("t").Number(double(E.Time) / 1e6).Key("type").String(Type.Name);
	if (E.Entity)
	{
		Out.Key("entity");
		WriteEntity(Out, E.Entity);
	}
	if (E.Cause)
	{
		Out.Key("cause");
		WriteId(Out, E.Cause);
	}
	if (E.Shift)
	{
		Out.Key("weight").Number(std::int64_t(1) << E.Shift);
	}
	if (From.Parts.size() > 1)
	{
		Out.Key("source").String(Sources[std::size_t(E.Id >> PartShift)]);
	}
	Out.Key(Type.bDecision ? "inputs" : "values").Open('{');
	for (std::size_t F = 0; F < Type.Fields.size(); ++F)
	{
		if (At.Field(F).Type != Kind::None)
		{
			Out.Key(Type.Fields[F].Name);
			WriteValue(Out, At.Field(F));
		}
	}
	Out.Close('}');
	if (Type.bDecision)
	{
		Out.Key("choice");
		WriteValue(Out, Slot(SlotChoice, At, {}));
		Out.Key("options").Open('[');
		for (std::uint32_t O = 0; O < E.Options; ++O)
		{
			Out.Open('[').String(At.Choice(O).Name);
			WriteValue(Out, At.Choice(O).Score);
			Out.Close(']');
		}
		Out.Close(']');
	}
}
}
