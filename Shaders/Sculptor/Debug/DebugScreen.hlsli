#ifndef DEBUG_SCREEN_HLSLI
#define DEBUG_SCREEN_HLSLI


#if SPT_META_PARAM_DEBUG_FEATURES

#include "Debug/DebugCommon.hlsli"
#include "Debug/DebugMessage.hlsli"

#include "ShaderToHuman/s2h.hlsl"
#include "ShaderToHuman/s2h_scatter.hlsl"
#include "ShaderToHuman/s2h_3d.hlsl"


// Output of all s2h functions using ContextScatter
void onGfxForAllScatter(int2 pxPos, float4 color)
{
	debug::WriteOverlayPixel(pxPos, color);
}


namespace debug
{

int2 GetCursorOverlayPixel()
{
	return int2(PARAMS_SHADER_DEBUG_COMMAND_BUFFER->mouseUV * PARAMS_SHADER_DEBUG_COMMAND_BUFFER->viewportSize);
}

// Keeps what earlier passes printed on top. Color is premultiplied, pixel must be inside of the viewport
void BlendUnderOverlay(int2 pixel, float4 color)
{
	const float4 previous = PARAMS_SHADER_DEBUG_COMMAND_BUFFER->overlayTexture.Load(pixel);
	PARAMS_SHADER_DEBUG_COMMAND_BUFFER->overlayTexture.Store(pixel, previous + color * (1.f - previous.a));
}


interface IScreenPrintable
{
	void PrintSelf<TPrinter : IScreenPrinter>(inout TPrinter printer);
}


// Text literals are written as T"text"
interface IScreenPrinter
{
	[mutating] void PrintCharacter(uint ascii);

	[mutating] void PrintLineEnd();

	[mutating] void PrintLine<each T : IScreenPrintable>(expand each T args)
	{
		expand (each args).PrintSelf(INOUT this);
		PrintLineEnd();
	}

	// Starts from the digit at firstDigitDivisor (power of 10)
	[mutating] void PrintDigits(uint value, uint firstDigitDivisor)
	{
		for (uint divisor = firstDigitDivisor; divisor > 0u; divisor /= 10u)
		{
			PrintCharacter('0' + (value / divisor) % 10u);
		}
	}

	[mutating] void PrintUnsigned(uint value)
	{
		uint divisor = 1u;
		while (value / divisor >= 10u)
		{
			divisor *= 10u;
		}

		PrintDigits(value, divisor);
	}

	[mutating] void PrintFixedPoint(float value)
	{
		uint integer  = uint(value);
		uint fraction = uint(round((value - integer) * 10000.f));

		if (fraction == 10000u)
		{
			++integer;
			fraction = 0u;
		}

		PrintUnsigned(integer);
		PrintCharacter('.');
		PrintDigits(fraction, 1000u);
	}
}


extension ContextGather : IScreenPrinter
{
	[mutating] void PrintCharacter(uint ascii)
	{
		s2h_printCharacter(INOUT this, ascii);
	}

	[mutating] void PrintLineEnd()
	{
		s2h_printLF(INOUT this);
	}
}


// Returns false for pixels outside of the panel, they can skip printing its text
bool BeginBottomLeftPanel(inout ContextGather ui, uint rowsNum)
{
	const float rowLength = 46.f;

	const float scale  = 2.f;
	const float margin = 8.f;

	const float2 size     = float2(rowLength, rowsNum) * s2h_fontSize() * scale + 2.f * margin;
	const float2 leftTop  = float2(0.f, PARAMS_SHADER_DEBUG_COMMAND_BUFFER->viewportSize.y - size.y);
	const float2 rightEnd = leftTop + size;

	s2h_drawRectangle(INOUT ui, leftTop, rightEnd, float4(0.f, 0.f, 0.f, 1.f));
	s2h_setScale(INOUT ui, scale);
	s2h_setCursor(INOUT ui, leftTop + margin);

	return all(ui.pxPos >= leftTop) && all(ui.pxPos < rightEnd);
}


// Prints on the overlay from a single thread of any pass
struct ScreenPrinter : IScreenPrinter
{
	__init(int2 pixel)
	{
		s2h_init(OUT ui);
		s2h_setScale(INOUT ui, 2u);
		s2h_setCursor(INOUT ui, pixel);
	}

	static ScreenPrinter AtCursor()
	{
		return ScreenPrinter(GetCursorOverlayPixel() + int2(12, 12));
	}

	[mutating] void SetColor(float3 color)
	{
		ui.textColor = float4(color, 1.f);
	}

	[mutating] void PrintLineEnd()
	{
		s2h_printLF(INOUT ui);
	}

	// Doesn't use s2h_printBlock for the background, because it leaves gaps between characters at scale 2
	[mutating] void PrintCharacter(uint ascii)
	{
		const int size = 8 * ui.scale;

		for (int y = 0; y < size; ++y)
		{
			for (int x = 0; x < size; ++x)
			{
				const int2 offset = int2(x, y);
				const bool isGlyph = s2h_fontLookup(ascii, offset / ui.scale);
				WriteOverlayPixel(ui.pxCursor + offset, isGlyph ? ui.textColor : float4(0.f, 0.f, 0.f, 0.5f));
			}
		}

		ui.pxCursor.x += size;
	}

	ContextScatter ui;
};


extension<let N : int> Array<uint, N> : IScreenPrintable
{
	void PrintSelf<TPrinter : IScreenPrinter>(inout TPrinter printer)
	{
		for (int i = 0; i < N; ++i)
		{
			printer.PrintCharacter(this[i]);
		}
	}
}

extension uint : IScreenPrintable
{
	void PrintSelf<TPrinter : IScreenPrinter>(inout TPrinter printer)
	{
		printer.PrintUnsigned(this);
	}
}

extension int : IScreenPrintable
{
	void PrintSelf<TPrinter : IScreenPrinter>(inout TPrinter printer)
	{
		if (this < 0)
		{
			printer.PrintCharacter('-');
		}

		printer.PrintUnsigned(uint(abs(this)));
	}
}

extension bool : IScreenPrintable
{
	void PrintSelf<TPrinter : IScreenPrinter>(inout TPrinter printer)
	{
		if (this)
		{
			T"true".PrintSelf(INOUT printer);
		}
		else
		{
			T"false".PrintSelf(INOUT printer);
		}
	}
}

extension float : IScreenPrintable
{
	void PrintSelf<TPrinter : IScreenPrinter>(inout TPrinter printer)
	{
		// Compared as bits, because the compiler can assume that floats are never nan or inf
		const uint magnitudeBits = asuint(this) & 0x7FFFFFFFu;
		const uint infinityBits  = 0x7F800000u;

		if (magnitudeBits > infinityBits)
		{
			T"nan".PrintSelf(INOUT printer);
			return;
		}

		if (this < 0.f)
		{
			printer.PrintCharacter('-');
		}

		if (magnitudeBits == infinityBits)
		{
			T"inf".PrintSelf(INOUT printer);
			return;
		}

		const float magnitude = abs(this);

		if (magnitude == 0.f || (magnitude >= 0.001f && magnitude < 1000000.f))
		{
			printer.PrintFixedPoint(magnitude);
			return;
		}

		// Limits are below 1 and 10, so that the mantissa never gets rounded to 10.0000
		float mantissa = magnitude;
		int exponent   = 0;

		while (mantissa >= 9.99995f)
		{
			mantissa /= 10.f;
			++exponent;
		}

		// Exponent limit stops the loop for denormals flushed to 0
		while (mantissa < 0.999995f && exponent > -45)
		{
			mantissa *= 10.f;
			--exponent;
		}

		printer.PrintFixedPoint(mantissa);
		printer.PrintCharacter('e');
		exponent.PrintSelf(INOUT printer);
	}
}

extension<T : IScreenPrintable, let N : int> vector<T, N> : IScreenPrintable
{
	void PrintSelf<TPrinter : IScreenPrinter>(inout TPrinter printer)
	{
		for (int i = 0; i < N; ++i)
		{
			if (i > 0)
			{
				printer.PrintCharacter(' ');
			}

			this[i].PrintSelf(INOUT printer);
		}
	}
}


// uiState has ContextGather::s2h_State, followed by values of widgets. Must match its size in ShaderDebugUtils.cpp
static const uint uiSlotsOffset = 4u;
static const uint uiSlotsNum    = 64u;


// 0 when the value wasn't changed by any widget
uint LoadUISlot(uint slot)
{
	SPT_CHECK_MSG(slot < uiSlotsNum, L"Invalid UI slot {}", slot);

	return PARAMS_SHADER_DEBUG_COMMAND_BUFFER->uiState.Load(uiSlotsOffset + slot);
}

float GetUIFloat(uint slot, float defaultValue)
{
	const uint valueBits = LoadUISlot(slot);
	return valueBits != 0u ? asfloat(valueBits) : defaultValue;
}

bool GetUIBool(uint slot, bool defaultValue)
{
	const uint value = LoadUISlot(slot);
	return value != 0u ? value == 2u : defaultValue;
}


// Widgets work only between BeginUI and EndUI, in one pass per frame that runs for every output pixel. Passes before it see new values in the next frame

void BeginUI(inout ContextGather ui)
{
	const int2 mousePixel    = PARAMS_SHADER_DEBUG_COMMAND_BUFFER->uiMousePixel;
	const uint3 mouseButtons = PARAMS_SHADER_DEBUG_COMMAND_BUFFER->uiMouseButtons;
	const bool isJustPressed = mouseButtons.z != 0u;

	ui.mouseInput = float4(mousePixel, mouseButtons.xy);

	if (isJustPressed)
	{
		// s2h stores the press position only on sliders, so they would also react to drags started elsewhere
		ui.s2h_State = int4(mousePixel, 0, 0);
	}
	else
	{
		for (uint i = 0u; i < uiSlotsOffset; ++i)
		{
			ui.s2h_State[i] = int(PARAMS_SHADER_DEBUG_COMMAND_BUFFER->uiState.Load(i));
		}
	}
}

// Not the pixel under the mouse, because drags can leave the viewport
bool IsUIStateWriter(in ContextGather ui)
{
	return all(int2(ui.pxPos) == 0);
}

void EndUI(inout ContextGather ui)
{
	int4 state;
	s2h_deinit(INOUT ui, OUT state);

	if (IsUIStateWriter(ui))
	{
		for (uint i = 0u; i < uiSlotsOffset; ++i)
		{
			PARAMS_SHADER_DEBUG_COMMAND_BUFFER->uiState.Store(i, uint(state[i]));
		}
	}
}

float UISlider(inout ContextGather ui, uint slot, uint widthInCharacters, float defaultValue, float minValue, float maxValue)
{
	const float previousValue = GetUIFloat(slot, defaultValue);

	float value = previousValue;
	s2h_sliderFloat(INOUT ui, widthInCharacters, INOUT value, minValue, maxValue);

	if (value != previousValue && IsUIStateWriter(ui))
	{
		// +0.0 is stored as -0.0, because 0 means that the value wasn't changed
		const uint valueBits = asuint(value);
		PARAMS_SHADER_DEBUG_COMMAND_BUFFER->uiState.Store(uiSlotsOffset + slot, valueBits != 0u ? valueBits : 0x80000000u);
	}

	return value;
}

bool UICheckBox(inout ContextGather ui, uint slot, bool defaultValue)
{
	const bool isChecked     = GetUIBool(slot, defaultValue);
	const bool isJustPressed = PARAMS_SHADER_DEBUG_COMMAND_BUFFER->uiMouseButtons.z != 0u;

	// True only for the pixel under the mouse
	const bool isHovered = s2h_checkBox(INOUT ui, isChecked);

	if (isHovered && isJustPressed)
	{
		PARAMS_SHADER_DEBUG_COMMAND_BUFFER->uiState.Store(uiSlotsOffset + slot, isChecked ? 1u : 2u);
	}

	return isChecked;
}

} // debug

#endif // SPT_META_PARAM_DEBUG_FEATURES

#endif // DEBUG_SCREEN_HLSLI
