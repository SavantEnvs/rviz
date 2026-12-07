// Fuzz loading an untrusted .rviz config into rviz's typed property tree, the way every Display,
// Tool, Panel and ViewController restores its settings (Display::load -> Property::load).
// Input: YAML text -> rviz::YamlConfigReader -> rviz::Config -> root->load(config) over a fixed tree
// with one property of each value type (Bool, Int, Float, String, Enum, EditableEnum, Vector,
// Quaternion, Color), then root->save() and YamlConfigWriter::writeString.
// The tree is rebuilt for every input, so each result depends only on that input.
#include <cstddef>
#include <cstdint>
#include <QString>
#include <rviz/config.h>
#include <rviz/yaml_config_reader.h>
#include <rviz/yaml_config_writer.h>
#include <rviz/properties/property.h>
#include <rviz/properties/bool_property.h>
#include <rviz/properties/int_property.h>
#include <rviz/properties/float_property.h>
#include <rviz/properties/string_property.h>
#include <rviz/properties/enum_property.h>
#include <rviz/properties/editable_enum_property.h>
#include <rviz/properties/vector_property.h>
#include <rviz/properties/quaternion_property.h>
#include <rviz/properties/color_property.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
  QString text = QString::fromUtf8(reinterpret_cast<const char*>(data), static_cast<int>(size));
  rviz::Config config;
  rviz::YamlConfigReader reader;
  reader.readString(config, text);
  if (reader.error())
    return 0;

  rviz::Property* root = new rviz::Property("Root", QVariant(), "root");
  new rviz::BoolProperty("Enabled", true, "", root);
  rviz::IntProperty* ip = new rviz::IntProperty("Queue Size", 10, "", root);
  ip->setMin(0);
  ip->setMax(10000);
  rviz::FloatProperty* fp = new rviz::FloatProperty("Alpha", 1.0f, "", root);
  fp->setMin(0);
  fp->setMax(1);
  new rviz::StringProperty("Topic", "/path", "", root);
  rviz::EnumProperty* ep = new rviz::EnumProperty("Pose Style", "None", "", root);
  ep->addOption("None", 0);
  ep->addOption("Axes", 1);
  ep->addOption("Arrows", 2);
  rviz::EditableEnumProperty* eep = new rviz::EditableEnumProperty("Fixed Frame", "map", "", root);
  eep->addOption("map");
  eep->addOption("odom");
  rviz::Property* group = new rviz::Property("Offset", QVariant(), "", root);
  new rviz::VectorProperty("Position", Ogre::Vector3::ZERO, "", group);
  new rviz::QuaternionProperty("Orientation", Ogre::Quaternion::IDENTITY, "", group);
  new rviz::ColorProperty("Color", QColor(25, 255, 0), "", root);

  root->load(config);
  // Read back the typed values the way displays do.
  (void)ep->getOptionInt();
  (void)static_cast<rviz::ColorProperty*>(root->subProp("Color"))->getOgreColor();
  (void)static_cast<rviz::VectorProperty*>(group->subProp("Position"))->getVector();
  (void)static_cast<rviz::QuaternionProperty*>(group->subProp("Orientation"))->getQuaternion();

  rviz::Config saved;
  root->save(saved);
  rviz::YamlConfigWriter writer;
  (void)writer.writeString(saved);
  delete root;
  return 0;
}
