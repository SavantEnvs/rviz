// Fuzz the .rviz config-file parser: rviz::YamlConfigReader::readString -> rviz::Config tree ->
// rviz::YamlConfigWriter::writeString, then parse the written YAML again (round trip).
// This is what `rviz -d file.rviz` and VisualizerApp do with an untrusted config file
// (VisualizationFrame::loadDisplayConfigHelper -> YamlConfigReader::readFile).
#include <cstddef>
#include <cstdint>
#include <QString>
#include <rviz/config.h>
#include <rviz/yaml_config_reader.h>
#include <rviz/yaml_config_writer.h>

static void walk(const rviz::Config& c, int depth)
{
  if (depth > 64)
    return;
  switch (c.getType())
  {
  case rviz::Config::Map:
  {
    int iv;
    float fv;
    bool bv;
    QString sv;
    for (rviz::Config::MapIterator it = c.mapIterator(); it.isValid(); it.advance())
    {
      QString key = it.currentKey();
      c.mapGetInt(key, &iv);
      c.mapGetFloat(key, &fv);
      c.mapGetBool(key, &bv);
      c.mapGetString(key, &sv);
      walk(it.currentChild(), depth + 1);
    }
    break;
  }
  case rviz::Config::List:
    for (int i = 0; i < c.listLength(); i++)
      walk(c.listChildAt(i), depth + 1);
    break;
  case rviz::Config::Value:
    (void)c.getValue().toString();
    break;
  default:
    break;
  }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
  QString text = QString::fromUtf8(reinterpret_cast<const char*>(data), static_cast<int>(size));
  rviz::Config config;
  rviz::YamlConfigReader reader;
  reader.readString(config, text);
  if (reader.error())
    return 0;
  walk(config, 0);

  rviz::YamlConfigWriter writer;
  QString out = writer.writeString(config);
  if (writer.error())
    return 0;

  rviz::Config again;
  rviz::YamlConfigReader reader2;
  reader2.readString(again, out);
  return 0;
}
