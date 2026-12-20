#include <Windows.h>
#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <iomanip>

#include <vfw.h>
#pragma comment(lib, "Vfw32.lib")

uint32_t VIDEO_WIDTH = 0;
uint32_t VIDEO_HEIGHT = 0;

uint32_t playbackSuperblockWidth = 0;
uint32_t playbackSuperblockHeight = 0;
uint32_t playbackSuperblockCount = 0;

std::vector<uint16_t> imageBuffer;

std::vector<uint8_t> playbackVideoData;

std::vector<std::vector<uint8_t>> playbackVideoChunks;
uint32_t playbackChunkIndex = 0;

struct MacroBlock
{
	uint16_t pixels[4];
};

struct CodeBook
{
	uint32_t depth = 0;
	uint32_t size = 0;
	std::vector<MacroBlock> blocks;
};


CodeBook codebook1;
CodeBook codebook2;
CodeBook codebook3;

size_t playbackFrameOffset = 0;
uint32_t playbackFrameIndex = 0;
uint32_t playbackFrameCount = 0;

int playbackCodebookIndex = 1;

bool playbackFinished = false;

int codebookIndex = 0;

struct RPLHeader
{
	uint32_t videoFormat;
	uint32_t width;
	uint32_t height;
	uint32_t bitsPerPixel;
	uint32_t fps;

	uint32_t soundFormat;
	uint32_t sampleRate;
	uint32_t channels;
	uint32_t bitsPerSample;

	uint32_t framesPerChunk;
	uint32_t numberOfChunks;
	uint32_t evenChunkSize;
	uint32_t oddChunkSize;

	uint32_t chunkCatalogOffset;
	uint32_t spriteOffset;
	uint32_t spriteSize;
};

struct RPLChunk
{
	uint64_t offset;
	uint64_t videoSize;
	uint64_t audioSize;
};


HDRAWDIB hDrawDib = nullptr;
HWND hVideoWindow = nullptr;

std::vector<uint8_t> testImage;

bool DecodeNextFrame();
void ConvertRGB555ToBGR24(const std::vector<uint16_t>& source, uint8_t* destination);


LRESULT CALLBACK VideoWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_PAINT:
	{
		PAINTSTRUCT ps;
		HDC hdc = BeginPaint(hwnd, &ps);

		BITMAPINFO bmi = {};
		bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth = VIDEO_WIDTH;
		bmi.bmiHeader.biHeight = VIDEO_HEIGHT;
		bmi.bmiHeader.biPlanes = 1;
		bmi.bmiHeader.biBitCount = 24;
		bmi.bmiHeader.biCompression = BI_RGB;
		bmi.bmiHeader.biSizeImage = static_cast<DWORD>(testImage.size());

		RECT rect;
		GetClientRect(hwnd, &rect);

		BOOL result = DrawDibDraw(
			hDrawDib,
			hdc,
			0,
			0,
			rect.right - rect.left,
			rect.bottom - rect.top,
			&bmi.bmiHeader,
			testImage.data(),
			0,
			0,
			VIDEO_WIDTH,
			VIDEO_HEIGHT,
			0
		);

		if (!result)
		{
			OutputDebugStringA("DrawDibDraw FAILED!\n");
		}

		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_TIMER:
	{
		if (!DecodeNextFrame())
		{
			KillTimer(hwnd, 1);
			return 0;
		}

		ConvertRGB555ToBGR24(imageBuffer, testImage.data());
		InvalidateRect(hwnd, nullptr, FALSE);
		return 0;
	}

	case WM_DESTROY:
		KillTimer(hwnd, 1);
		PostQuitMessage(0);
		return 0;
	}

	return DefWindowProc(hwnd, msg, wParam, lParam);
}

bool ReadAt(std::ifstream& file, uint64_t offset, uint8_t* data, size_t size)
{
	file.clear();
	file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);

	if (!file)
	{
		return false;
	}

	file.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(size));

	return file.gcount() == static_cast<std::streamsize>(size);
}

bool GetHeaderValue(const std::vector<std::string>& lines, const std::string& key, uint32_t& value)
{
	for (const std::string& line : lines)
	{
		if (line.find(key) != std::string::npos)
		{
			char* end = nullptr;
			unsigned long number = std::strtoul(line.c_str(), &end, 10);

			if (end == line.c_str())
			{
				return false;
			}

			value = static_cast<uint32_t>(number);
			return true;
		}
	}

	return false;
}

bool ReadHeader(std::ifstream& file, RPLHeader& header)
{
	std::vector<std::string> lines;
	std::string line;
	bool foundEnd = false;

	while (std::getline(file, line))
	{
		lines.push_back(line);

		if (line.find("(no keys)") != std::string::npos)
		{
			foundEnd = true;
			break;
		}
	}

	if (!foundEnd)
	{
		std::cout << "ERROR: Header end not found\n";
		return false;
	}

	std::cout << "Header end: " << file.tellg() << "\n\n";

	if (!GetHeaderValue(lines, "video format", header.videoFormat)) return false;
	if (!GetHeaderValue(lines, "x size in pixels", header.width)) return false;
	if (!GetHeaderValue(lines, "y size in pixels", header.height)) return false;
	if (!GetHeaderValue(lines, "bits per pixel", header.bitsPerPixel)) return false;
	if (!GetHeaderValue(lines, "frames per second", header.fps)) return false;

	if (!GetHeaderValue(lines, "sound format", header.soundFormat)) return false;
	if (!GetHeaderValue(lines, "Hz Samples", header.sampleRate)) return false;
	if (!GetHeaderValue(lines, "channel", header.channels)) return false;
	if (!GetHeaderValue(lines, "bits per sample", header.bitsPerSample)) return false;

	if (!GetHeaderValue(lines, "frames per chunk", header.framesPerChunk)) return false;
	if (!GetHeaderValue(lines, "number of chunks", header.numberOfChunks)) return false;
	if (!GetHeaderValue(lines, "even chunk size", header.evenChunkSize)) return false;
	if (!GetHeaderValue(lines, "odd chunk size", header.oddChunkSize)) return false;

	if (!GetHeaderValue(lines, "offset to chunk cat", header.chunkCatalogOffset)) return false;
	if (!GetHeaderValue(lines, "offset to sprite", header.spriteOffset)) return false;
	if (!GetHeaderValue(lines, "size of sprite", header.spriteSize)) return false;

	return true;
}

bool ReadChunkCatalog(std::ifstream& file, uint64_t catalogOffset, std::vector<RPLChunk>& chunks)
{
	file.clear();
	file.seekg(static_cast<std::streamoff>(catalogOffset), std::ios::beg);

	if (!file)
	{
		return false;
	}

	std::string line;

	while (std::getline(file, line))
	{
		if (line.empty())
		{
			continue;
		}

		unsigned long long offset = 0;
		unsigned long long videoSize = 0;
		unsigned long long audioSize = 0;

		if (::sscanf_s(line.c_str(), "%llu,%llu;%llu", &offset, &videoSize, &audioSize) != 3)
		{
			std::cout << "WARNING: Invalid catalog line: " << line << "\n";
			continue;
		}

		RPLChunk chunk;

		chunk.offset = offset;
		chunk.videoSize = videoSize;
		chunk.audioSize = audioSize;

		chunks.push_back(chunk);
	}

	return !chunks.empty();
}

uint32_t ReadLE32(const uint8_t* data)
{
	return static_cast<uint32_t>(data[0]) |
		(static_cast<uint32_t>(data[1]) << 8) |
		(static_cast<uint32_t>(data[2]) << 16) |
		(static_cast<uint32_t>(data[3]) << 24);
}

class BitReader
{
private:
	const uint8_t* data;
	size_t size;
	size_t bitPosition;

public:

	size_t GetRemainingBits() const
	{
		return size * 8 - bitPosition;
	}

	BitReader(const uint8_t* buffer, size_t bufferSize)
	{
		data = buffer;
		size = bufferSize;
		bitPosition = 0;
	}

	bool ReadBits(unsigned count, uint32_t& value)
	{
		if (count > 32 || bitPosition + count > size * 8)
		{
			return false;
		}

		value = 0;

		for (unsigned i = 0; i < count; i++)
		{
			size_t byteIndex = bitPosition / 8;
			unsigned bitIndex = static_cast<unsigned>(bitPosition % 8);

			uint32_t bit = (data[byteIndex] >> bitIndex) & 1;

			value |= bit << i;
			bitPosition++;
		}

		return true;
	}

	size_t GetPosition() const
	{
		return bitPosition;
	}

	bool SkipBits(size_t count)
	{
		if (count > size * 8 - bitPosition)
		{
			return false;
		}

		bitPosition += count;
		return true;
	}
};

bool DecodeSkipCount(BitReader& reader, uint32_t& value)
{
	uint32_t bit = 0;
	uint32_t part = 0;

	value = 0;

	if (!reader.ReadBits(1, bit))
	{
		return false;
	}

	value = bit;

	if (bit == 0)
	{
		return true;
	}

	if (!reader.ReadBits(3, part))
	{
		return false;
	}

	value += part;

	if (value != 8)
	{
		return true;
	}

	if (!reader.ReadBits(7, part))
	{
		return false;
	}

	value += part;

	if (value != 135)
	{
		return true;
	}

	if (!reader.ReadBits(12, part))
	{
		return false;
	}

	value += part;

	return true;
}

bool UnpackCodebook(BitReader& reader, uint32_t count, CodeBook& codebook)
{
	codebook.size = count;
	codebook.blocks.resize(count);

	for (uint32_t i = 0; i < count; i++)
	{
		uint32_t mask = 0;
		uint32_t color0 = 0;
		uint32_t color1 = 0;

		if (!reader.ReadBits(4, mask) ||
			!reader.ReadBits(15, color0) ||
			!reader.ReadBits(15, color1))
		{
			std::cout << "Codebook data is truncated!\n";
			return false;
		}

		for (int j = 0; j < 4; j++)
		{
			codebook.blocks[i].pixels[j] = (mask & (1u << j)) ? static_cast<uint16_t>(color1) : static_cast<uint16_t>(color0);
		}
	}

	return true;
}

bool DecodeMacroBlock(BitReader& reader, const CodeBook& codebook1, const CodeBook& codebook2, const CodeBook& codebook3, int& codebookIndex, uint32_t superblockIndex, MacroBlock& result)
{
	static const int transitions[3][2] =
	{
		{ 2, 1 },
		{ 0, 2 },
		{ 1, 0 }
	};

	uint32_t bit = 0;

	if (!reader.ReadBits(1, bit))
	{
		return false;
	}

	if (bit != 0)
	{
		uint32_t transitionBit = 0;

		if (!reader.ReadBits(1, transitionBit))
		{
			return false;
		}

		codebookIndex = transitions[codebookIndex][transitionBit];
	}

	const CodeBook* selectedCodebook = nullptr;

	if (codebookIndex == 0)
	{
		selectedCodebook = &codebook1;
	}
	else if (codebookIndex == 1)
	{
		selectedCodebook = &codebook2;
	}
	else
	{
		selectedCodebook = &codebook3;
	}

	uint32_t blockIndex = 0;

	if (!reader.ReadBits(selectedCodebook->depth, blockIndex))
	{
		return false;
	}

	if (codebookIndex == 1)
	{
		blockIndex += superblockIndex * (1u << codebook2.depth);
	}

	if (blockIndex >= selectedCodebook->size || blockIndex >= selectedCodebook->blocks.size())
	{
		result = {};
		return true;
	}

	result = selectedCodebook->blocks[blockIndex];

	return true;
}

bool DecodeSuperBlock(
	BitReader& reader,
	const CodeBook& codebook1,
	const CodeBook& codebook2,
	const CodeBook& codebook3,
	int& codebookIndex,
	uint32_t superblockIndex,
	uint32_t frameFlags,
	std::vector<uint16_t>& image)
{
	static const uint16_t maskMatrix[16] =
	{
		0x0001, 0x0002, 0x0010, 0x0020,
		0x0004, 0x0008, 0x0040, 0x0080,
		0x0100, 0x0200, 0x1000, 0x2000,
		0x0400, 0x0800, 0x4000, 0x8000
	};

	const int xOffsets[16] =
	{
		0, 2, 4, 6,
		0, 2, 4, 6,
		0, 2, 4, 6,
		0, 2, 4, 6
	};

	const int yOffsets[16] =
	{
		0, 0, 0, 0,
		2, 2, 2, 2,
		4, 4, 4, 4,
		6, 6, 6, 6
	};

	uint32_t macroblockCount = 0;

	if (playbackSuperblockWidth == 0 || superblockIndex >= playbackSuperblockCount)
	{
		return false;
	}

	if (image.size() < static_cast<size_t>(VIDEO_WIDTH) * VIDEO_HEIGHT)
	{
		return false;
	}

	int superblockX = static_cast<int>(superblockIndex % playbackSuperblockWidth) * 8;
	int superblockY = static_cast<int>(superblockIndex / playbackSuperblockWidth) * 8;

	uint16_t pixels[64] = {};

	for (int y = 0; y < 8; y++)
	{
		for (int x = 0; x < 8; x++)
		{
			int imageX = superblockX + x;
			int imageY = superblockY + y;

			if (imageX < static_cast<int>(VIDEO_WIDTH) && imageY < static_cast<int>(VIDEO_HEIGHT))
			{
				pixels[y * 8 + x] = image[imageY * VIDEO_WIDTH + imageX];
			}
		}
	}

	uint32_t multiMask = 0;

	while (reader.GetRemainingBits() >= 1)
	{
		uint32_t controlBit = 0;

		if (!reader.ReadBits(1, controlBit))
		{
			return false;
		}

		if (controlBit != 0)
		{
			break;
		}

		MacroBlock macroblock;
		uint32_t mask = 0;

		if (!DecodeMacroBlock(reader, codebook1, codebook2, codebook3, codebookIndex, superblockIndex, macroblock))
		{
			return false;
		}

		macroblockCount++;

		if (!reader.ReadBits(16, mask))
		{
			std::cout << "ERROR: reading 16-bit mask\n";
			return false;
		}

		multiMask |= mask;

		for (int i = 0; i < 16; i++)
		{
			if (mask & maskMatrix[i])
			{
				int x = xOffsets[i];
				int y = yOffsets[i];

				pixels[y * 8 + x] = macroblock.pixels[0];
				pixels[y * 8 + x + 1] = macroblock.pixels[1];
				pixels[(y + 1) * 8 + x] = macroblock.pixels[2];
				pixels[(y + 1) * 8 + x + 1] = macroblock.pixels[3];
			}
		}
	}

	if (reader.GetRemainingBits() < 1)
	{
		std::cout << "ERROR: reading 16-bit mask\n";
		return false;
	}

	uint32_t controlBit = 0;

	if (!reader.ReadBits(1, controlBit))
	{
		std::cout << "ERROR: reading 16-bit mask\n";
		return false;
	}

	if (controlBit == 0)
	{
		uint32_t invMask = 0;

		if (!reader.ReadBits(4, invMask))
		{
			std::cout << "ERROR: reading 16-bit mask\n";
			return false;
		}

		for (int i = 0; i < 4; i++)
		{
			if (invMask & (1u << i))
			{
				multiMask ^= 0xFu << (i * 4);
			}
			else
			{
				uint32_t maskPart = 0;

				if (!reader.ReadBits(4, maskPart))
				{
					std::cout << "ERROR: reading 16-bit mask\n";
					return false;
				}

				multiMask ^= maskPart << (i * 4);
			}
		}

		for (int i = 0; i < 16; i++)
		{
			if (multiMask & maskMatrix[i])
			{
				MacroBlock macroblock;

				if (!DecodeMacroBlock(reader, codebook1, codebook2, codebook3, codebookIndex, superblockIndex, macroblock))
				{
					std::cout << "ERROR: reading 16-bit mask\n";
					return false;
				}

				macroblockCount++;

				int x = xOffsets[i];
				int y = yOffsets[i];

				pixels[y * 8 + x] = macroblock.pixels[0];
				pixels[y * 8 + x + 1] = macroblock.pixels[1];
				pixels[(y + 1) * 8 + x] = macroblock.pixels[2];
				pixels[(y + 1) * 8 + x + 1] = macroblock.pixels[3];
			}
		}
	}
	else if (frameFlags & (1u << 16))
	{
		while (reader.GetRemainingBits() >= 1)
		{
			uint32_t updateBit = 0;

			if (!reader.ReadBits(1, updateBit))
			{
				std::cout << "ERROR: reading 16-bit mask\n";
				return false;
			}

			if (updateBit != 0)
			{
				break;
			}

			MacroBlock macroblock;
			uint32_t blockIndex = 0;

			if (!DecodeMacroBlock(reader, codebook1, codebook2, codebook3, codebookIndex, superblockIndex, macroblock))
			{
				std::cout << "ERROR: reading 16-bit mask\n";
				return false;
			}

			macroblockCount++;

			if (!reader.ReadBits(4, blockIndex) || blockIndex >= 16)
			{
				std::cout << "ERROR: reading 16-bit mask\n";
				return false;
			}

			int x = xOffsets[blockIndex];
			int y = yOffsets[blockIndex];

			pixels[y * 8 + x] = macroblock.pixels[0];
			pixels[y * 8 + x + 1] = macroblock.pixels[1];
			pixels[(y + 1) * 8 + x] = macroblock.pixels[2];
			pixels[(y + 1) * 8 + x + 1] = macroblock.pixels[3];
		}
	}

	for (int y = 0; y < 8; y++)
	{
		for (int x = 0; x < 8; x++)
		{
			int imageX = superblockX + x;
			int imageY = superblockY + y;

			if (imageX < static_cast<int>(VIDEO_WIDTH) && imageY < static_cast<int>(VIDEO_HEIGHT))
			{
				image[imageY * VIDEO_WIDTH + imageX] = pixels[y * 8 + x];
			}
		}
	}

	return true;
}



bool DecodeNextFrame()
{
	if (playbackFinished)
	{
		return false;
	}

	// Переход к следующему видеоблоку
	if (playbackFrameIndex >= playbackFrameCount)
	{
		playbackChunkIndex++;

		if (playbackChunkIndex >= playbackVideoChunks.size())
		{
			std::cout << "Playback finished!\n";
			playbackFinished = true;
			return false;
		}

		playbackVideoData = playbackVideoChunks[playbackChunkIndex];
		playbackFrameOffset = 0;
		playbackFrameIndex = 0;

		std::cout << "\nSwitching to video chunk " << playbackChunkIndex << "\n";
	}

	if (playbackFrameOffset + 8 > playbackVideoData.size())
	{
		playbackFinished = true;
		return false;
	}

	uint32_t frameFlags = ReadLE32(playbackVideoData.data() + playbackFrameOffset);
	uint32_t frameSize = ReadLE32(playbackVideoData.data() + playbackFrameOffset + 4);

	if (frameSize < 8 || frameSize > playbackVideoData.size() - playbackFrameOffset)
	{
		std::cout << "Invalid frame size!\n";
		playbackFinished = true;
		return false;
	}

	BitReader reader(playbackVideoData.data() + playbackFrameOffset + 8, frameSize - 8);

	playbackCodebookIndex = 1;

	for (int i = 0; i < 3; i++)
	{
		if (frameFlags & (1u << (17 + i)))
		{
			uint32_t depth = 0;
			uint32_t codebookSize = 0;

			if (i == 2)
			{
				if (!reader.ReadBits(20, codebookSize) || codebookSize == 0)
				{
					playbackFinished = true;
					return false;
				}

				while ((1u << depth) < codebookSize)
				{
					depth++;
				}
			}
			else
			{
				if (!reader.ReadBits(4, depth))
				{
					playbackFinished = true;
					return false;
				}

				codebookSize = (i == 0) ? (1u << depth) : (playbackSuperblockCount << depth);
			}

			CodeBook* selectedCodebook = (i == 0) ? &codebook1 : (i == 1) ? &codebook2 : &codebook3;
			selectedCodebook->depth = depth;

			if (!UnpackCodebook(reader, codebookSize, *selectedCodebook))
			{
				playbackFinished = true;
				return false;
			}
		}
	}

	int64_t skip = -1;
	uint32_t decodedSuperblocks = 0;

	for (uint32_t i = 0; i < playbackSuperblockCount; i++)
	{
		if (skip == -1)
		{
			uint32_t skipCount = 0;

			if (!DecodeSkipCount(reader, skipCount))
			{
				playbackFinished = true;
				return false;
			}

			skip = skipCount;
		}

		if (skip == 0)
		{
			if (!DecodeSuperBlock(reader, codebook1, codebook2, codebook3, playbackCodebookIndex, i, frameFlags, imageBuffer))
			{
				playbackFinished = true;
				return false;
			}

			decodedSuperblocks++;
		}

		skip--;
	}

	std::cout << "Chunk " << playbackChunkIndex;
	std::cout << ", Frame " << playbackFrameIndex;
	std::cout << ", Superblocks: " << decodedSuperblocks << "\n";

	playbackFrameOffset += frameSize;
	playbackFrameIndex++;

	return true;
}

bool SaveBMP(const char* filename, const std::vector<uint16_t>& image)
{
	std::ofstream file(filename, std::ios::binary);

	if (!file.is_open())
	{
		return false;
	}

	BITMAPFILEHEADER fileHeader = {};
	BITMAPINFOHEADER infoHeader = {};

	int width = VIDEO_WIDTH;
	int height = VIDEO_HEIGHT;
	int rowSize = (width * 3 + 3) & ~3;
	int imageSize = rowSize * height;

	fileHeader.bfType = 0x4D42;
	fileHeader.bfSize = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + imageSize;
	fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);

	infoHeader.biSize = sizeof(BITMAPINFOHEADER);
	infoHeader.biWidth = width;
	infoHeader.biHeight = height;
	infoHeader.biPlanes = 1;
	infoHeader.biBitCount = 24;
	infoHeader.biCompression = BI_RGB;
	infoHeader.biSizeImage = imageSize;

	file.write(reinterpret_cast<const char*>(&fileHeader), sizeof(fileHeader));
	file.write(reinterpret_cast<const char*>(&infoHeader), sizeof(infoHeader));

	std::vector<uint8_t> row(rowSize, 0);

	for (int y = height - 1; y >= 0; y--)
	{
		for (int x = 0; x < width; x++)
		{
			uint16_t pixel = image[y * width + x];

			uint8_t b = static_cast<uint8_t>((pixel & 0x1F) * 255 / 31);
			uint8_t g = static_cast<uint8_t>(((pixel >> 5) & 0x1F) * 255 / 31);
			uint8_t r = static_cast<uint8_t>(((pixel >> 10) & 0x1F) * 255 / 31);

			row[x * 3 + 0] = b;
			row[x * 3 + 1] = g;
			row[x * 3 + 2] = r;
		}

		file.write(reinterpret_cast<const char*>(row.data()), rowSize);
	}

	return file.good();
}

void ConvertRGB555ToBGR24(const std::vector<uint16_t>& source, uint8_t* destination)
{
	for (uint32_t y = 0; y < VIDEO_HEIGHT; y++)
	{
		for (uint32_t x = 0; x < VIDEO_WIDTH; x++)
		{
			size_t sourceIndex = y * VIDEO_WIDTH + x;
			size_t destinationIndex = ((VIDEO_HEIGHT - 1 - y) * VIDEO_WIDTH + x) * 3;

			uint16_t pixel = source[sourceIndex];

			uint8_t r = static_cast<uint8_t>((pixel & 0x7C00) >> 10);
			uint8_t g = static_cast<uint8_t>((pixel & 0x03E0) >> 5);
			uint8_t b = static_cast<uint8_t>(pixel & 0x001F);

			destination[destinationIndex + 0] = static_cast<uint8_t>((b * 255) / 31);
			destination[destinationIndex + 1] = static_cast<uint8_t>((g * 255) / 31);
			destination[destinationIndex + 2] = static_cast<uint8_t>((r * 255) / 31);
		}
	}
}

int main()
{
	std::ifstream file("CORE.RPL", std::ios::binary);

	if (!file.is_open())
	{
		std::cout << "ERROR: Cannot open CORE.RPL\n";
		std::cin.get();
		return 1;
	}

	file.seekg(0, std::ios::end);
	uint64_t fileSize = static_cast<uint64_t>(file.tellg());
	file.seekg(0, std::ios::beg);

	std::cout << "File size: " << fileSize << " bytes\n\n";

	RPLHeader header = {};

	if (!ReadHeader(file, header))
	{
		std::cout << "ERROR: Cannot read RPL header\n";
		std::cin.get();
		return 1;
	}

	if (header.videoFormat != 124)
	{
		std::cout << "ERROR: Unsupported video format: " << header.videoFormat << "\n";
		std::cin.get();
		return 1;
	}

	if (header.width == 0 || header.height == 0 || header.fps == 0 || header.numberOfChunks == 0 || header.framesPerChunk == 0)
	{
		std::cout << "ERROR: Invalid video parameters!\n";
		std::cin.get();
		return 1;
	}

	VIDEO_WIDTH = header.width;
	VIDEO_HEIGHT = header.height;

	playbackSuperblockWidth = (VIDEO_WIDTH + 7) / 8;
	playbackSuperblockHeight = (VIDEO_HEIGHT + 7) / 8;
	playbackSuperblockCount = playbackSuperblockWidth * playbackSuperblockHeight;

	imageBuffer.assign(static_cast<size_t>(VIDEO_WIDTH) * VIDEO_HEIGHT, 0);
	testImage.resize(static_cast<size_t>(VIDEO_WIDTH) * VIDEO_HEIGHT * 3);

	std::cout << "VIDEO:\n";
	std::cout << "Format: " << header.videoFormat << "\n";
	std::cout << "Resolution: " << header.width << " x " << header.height << "\n";
	std::cout << "Bits per pixel: " << header.bitsPerPixel << "\n";
	std::cout << "FPS: " << header.fps << "\n\n";

	std::cout << "AUDIO:\n";
	std::cout << "Format: " << header.soundFormat << "\n";
	std::cout << "Sample rate: " << header.sampleRate << "\n";
	std::cout << "Channels: " << header.channels << "\n";
	std::cout << "Bits per sample: " << header.bitsPerSample << "\n\n";

	std::cout << "CHUNKS:\n";
	std::cout << "Frames per chunk: " << header.framesPerChunk << "\n";
	std::cout << "Number of chunks: " << header.numberOfChunks << "\n";
	std::cout << "Even chunk size: " << header.evenChunkSize << "\n";
	std::cout << "Odd chunk size: " << header.oddChunkSize << "\n\n";

	std::cout << "SPRITE:\n";
	std::cout << "Offset: " << header.spriteOffset << "\n";
	std::cout << "Size: " << header.spriteSize << "\n\n";

	std::vector<uint8_t> spriteData(header.spriteSize);

	if (!ReadAt(file, header.spriteOffset, spriteData.data(), spriteData.size()))
	{
		std::cout << "ERROR: Cannot read sprite\n";
		std::cin.get();
		return 1;
	}

	std::cout << "Sprite successfully read: " << spriteData.size() << " bytes\n\n";

	std::vector<RPLChunk> chunks;

	if (!ReadChunkCatalog(file, header.chunkCatalogOffset, chunks))
	{
		std::cout << "ERROR: Cannot read chunk catalog\n";
		std::cin.get();
		return 1;
	}

	std::cout << "CHUNK CATALOG:\n";

	for (size_t i = 0; i < chunks.size(); i++)
	{
		std::cout << i << ": Offset = " << chunks[i].offset;
		std::cout << ", Video = " << chunks[i].videoSize;
		std::cout << ", Audio = " << chunks[i].audioSize << "\n";
	}

	std::cout << "\nCatalog entries: " << chunks.size() << "\n";

	if (chunks.size() != header.numberOfChunks)
	{
		std::cout << "WARNING: Header and catalog entry counts differ!\n";
	}





	playbackVideoChunks.clear();

	for (size_t i = 0; i < header.numberOfChunks && i < chunks.size(); i++)
	{
		std::vector<uint8_t> chunkData(static_cast<size_t>(chunks[i].videoSize));

		if (!ReadAt(file, chunks[i].offset, chunkData.data(), chunkData.size()))
		{
			std::cout << "ERROR: Cannot read video chunk " << i << "\n";
			std::cin.get();
			return 1;
		}

		playbackVideoChunks.push_back(std::move(chunkData));
	
		std::cout << "Loaded video chunk " << i << ": " << chunks[i].videoSize << " bytes\n";
	}
	
	if (playbackVideoChunks.size() != header.numberOfChunks)
	{
		std::cout << "ERROR: Not all video chunks were loaded!\n";
		std::cin.get();
		return 1;
	}

	std::vector<uint8_t> videoData = playbackVideoChunks[0];
	playbackVideoData = videoData;


	//------------------------------------------------
	// step 1


	uint32_t frameFlags = ReadLE32(videoData.data());
	uint32_t frameSize = ReadLE32(videoData.data() + 4);

	std::cout << "\nESCAPE 124 FRAME HEADER:\n";
	std::cout << "Frame flags: 0x" << std::hex << std::uppercase << frameFlags << "\n";
	std::cout << "Frame size: " << std::dec << frameSize << " bytes\n";

	std::cout << "Codebook flags:\n";

	for (int i = 0; i < 3; i++)
	{
		std::cout << "Codebook " << i << ": " << ((frameFlags >> (17 + i)) & 1) << "\n";
	}


	//------------------------------------------------
	// step 2

	//uint32_t frameSize = ReadLE32(videoData.data() + 4);
	frameSize = ReadLE32(videoData.data() + 4);

	if (frameSize < 8 || frameSize > videoData.size())
	{
		std::cout << "Invalid frame size!\n";
		return 1;
	}

	BitReader bitReader(videoData.data() + 8, frameSize - 8);
	
	uint32_t depth1 = 0;
	uint32_t depth2 = 0;
	uint32_t size3 = 0;

	if (!bitReader.ReadBits(4, depth1))
	{
		return 1;
	}

	codebook1.depth = depth1;

	if (!UnpackCodebook(bitReader, 1u << depth1, codebook1))
	{
		return 1;
	}

	if (!bitReader.ReadBits(4, depth2))
	{
		return 1;
	}

	codebook2.depth = depth2;

	if (!UnpackCodebook(bitReader, 1040u << depth2, codebook2))
	{
		return 1;
	}

	if (!bitReader.ReadBits(20, size3))
	{
		return 1;
	}

	uint32_t depth3 = 0;

	while ((1u << depth3) < size3)
	{
		depth3++;
	}

	codebook3.depth = depth3;

	if (!UnpackCodebook(bitReader, size3, codebook3))
	{
		return 1;
	}

	std::cout << "\nCODEBOOK DECODE SUCCESS!\n";

	std::cout << "Codebook 1: " << codebook1.size << " entries\n";
	std::cout << "Codebook 2: " << codebook2.size << " entries\n";
	std::cout << "Codebook 3: " << codebook3.size << " entries\n";

	std::cout << "Codebook 1 depth: " << codebook1.depth << "\n";
	std::cout << "Codebook 2 depth: " << codebook2.depth << "\n";
	std::cout << "Codebook 3 depth: " << codebook3.depth << "\n";

	std::cout << "Bits consumed: " << bitReader.GetPosition() << "\n";
	std::cout << "Bits remaining: " << (frameSize - 8) * 8 - bitReader.GetPosition() << "\n";
	
	
	
	uint32_t skipCount = 0;

	if (!DecodeSkipCount(bitReader, skipCount))
	{
		std::cout << "Failed to decode skip count!\n";
		return 1;
	}

	std::cout << "\nSUPERBLOCK DECODING:\n";
	std::cout << "First skip count: " << skipCount << "\n";
	std::cout << "Superblocks in frame: 1040\n";
	std::cout << "Bits consumed: " << bitReader.GetPosition() << "\n";
	std::cout << "Bits remaining: " << frameSize * 8 - 64 - bitReader.GetPosition() << "\n";
	

	playbackChunkIndex = 0;
	playbackFrameOffset = frameSize;
	playbackFrameIndex = 1;
	playbackFrameCount = header.framesPerChunk;
	playbackCodebookIndex = 1;
	playbackFinished = false;

	ConvertRGB555ToBGR24(imageBuffer, testImage.data());

	WNDCLASSEX wc = {};
	wc.cbSize = sizeof(WNDCLASSEX);
	wc.lpfnWndProc = VideoWndProc;
	wc.hInstance = GetModuleHandle(nullptr);
	wc.lpszClassName = L"RPLVideoWindow";
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);

	RegisterClassEx(&wc);

	hDrawDib = DrawDibOpen();


	//int windowWidth = static_cast<int>(VIDEO_WIDTH) + 16;
	//int windowHeight = static_cast<int>(VIDEO_HEIGHT) + 39;

	int windowWidth = static_cast<int>(VIDEO_WIDTH) * 2;
	int windowHeight = static_cast<int>(VIDEO_HEIGHT) * 2;


	hVideoWindow = CreateWindowEx(
		0,
		L"RPLVideoWindow",
		L"RPL Player - DrawDib",
		WS_OVERLAPPEDWINDOW,
		CW_USEDEFAULT,
		CW_USEDEFAULT,
		windowWidth,
		windowHeight,
		nullptr,
		nullptr,
		GetModuleHandle(nullptr),
		nullptr
	);

	if (hVideoWindow == nullptr || hDrawDib == nullptr)
	{
		std::cout << "Failed to create video window or DrawDib!" << std::endl;
		return 1;
	}

	ShowWindow(hVideoWindow, SW_SHOW);
	UpdateWindow(hVideoWindow);

	SetTimer(hVideoWindow, 1, max(1u, 1000u / header.fps), nullptr);

	MSG msg = {};

	while (GetMessage(&msg, nullptr, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}

	DrawDibClose(hDrawDib);
	hDrawDib = nullptr;


	std::cin.get();

	return 0;
}
