// Fuzz rviz's Path display (src/rviz/default_plugin/path_display.cpp): the input is a script of
// property changes (the settings a .rviz file or the user sets: Line Style, Buffer Length, Pose
// Style, line width, axes and arrow geometry, offset) interleaved with nav_msgs/Path messages, which
// are handed to PathDisplay::processMessage as MessageFilterDisplay does for every message received
// on the subscribed topic. This reaches the buffer/axes/arrow reallocation code that upstream fixed
// in 5041755b ("Fix segfault in PathDisplay").
//
// The display runs inside a minimal DisplayContext: an Ogre scene manager, rviz's own FrameManager
// (a tf2 buffer with fixed frame "map", so a "map" header resolves to the identity transform), and
// Qt's offscreen platform. roscpp is initialised without a master (NoRosout, a master URI nobody
// listens on): the one master call, the TransformListener's /tf subscription at start-up, fails.
// A fresh PathDisplay is created for each input and deleted afterwards, and the FrameManager's
// transform cache is cleared at the start of each input, so no state carries between inputs.
#include <fuzzer/FuzzedDataProvider.h>

#include <QApplication>
#include <QString>

#include <OgreDefaultHardwareBufferManager.h>
#include <OgreLogManager.h>
#include <OgreMaterialManager.h>
#include <OgreRoot.h>
#include <OgreSceneManager.h>

#include <ros/callback_queue.h>
#include <ros/console.h>
#include <ros/master.h>
#include <ros/ros.h>

#include <nav_msgs/Path.h>

#include <rviz/default_plugin/path_display.h>
#include <rviz/display_context.h>
#include <rviz/frame_manager.h>
#include <rviz/properties/property.h>

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <unistd.h>

namespace
{
class FuzzContext : public rviz::DisplayContext
{
public:
  FuzzContext(Ogre::SceneManager* sm, rviz::FrameManager* fm) : sm_(sm), fm_(fm)
  {
  }
  Ogre::SceneManager* getSceneManager() const override
  {
    return sm_;
  }
  rviz::WindowManagerInterface* getWindowManager() const override
  {
    return nullptr;
  }
  rviz::SelectionManager* getSelectionManager() const override
  {
    return nullptr;
  }
  rviz::FrameManager* getFrameManager() const override
  {
    return fm_;
  }
  QString getFixedFrame() const override
  {
    return "map";
  }
  uint64_t getFrameCount() const override
  {
    return 0;
  }
  rviz::DisplayFactory* getDisplayFactory() const override
  {
    return nullptr;
  }
  ros::CallbackQueueInterface* getUpdateQueue() override
  {
    return &update_queue_;
  }
  ros::CallbackQueueInterface* getThreadedQueue() override
  {
    return &threaded_queue_;
  }
  void handleChar(QKeyEvent*, rviz::RenderPanel*) override
  {
  }
  void handleMouseEvent(const rviz::ViewportMouseEvent&) override
  {
  }
  rviz::ToolManager* getToolManager() const override
  {
    return nullptr;
  }
  rviz::ViewManager* getViewManager() const override
  {
    return nullptr;
  }
  rviz::DisplayGroup* getRootDisplayGroup() const override
  {
    return nullptr;
  }
  uint32_t getDefaultVisibilityBit() const override
  {
    return 1;
  }
  rviz::BitAllocator* visibilityBits() override
  {
    return nullptr;
  }
  void setStatus(const QString&) override
  {
  }
  void queueRender() override
  {
  }

private:
  Ogre::SceneManager* sm_;
  rviz::FrameManager* fm_;
  ros::CallbackQueue update_queue_;
  ros::CallbackQueue threaded_queue_;
};

// processMessage is protected; expose it the way MessageFilterDisplay calls it.
class FuzzPathDisplay : public rviz::PathDisplay
{
public:
  void feed(const nav_msgs::Path::ConstPtr& msg)
  {
    ++messages_received_;
    processMessage(msg);
  }
};

QApplication* g_app;
Ogre::SceneManager* g_scene;
rviz::FrameManager* g_frames;
FuzzContext* g_context;
std::string g_media = "ogre_media/models";

const char* const kFrames[] = {"map", "", "base_link"};
const char* const kLineStyles[] = {"Lines", "Billboards", "bogus"};
const char* const kPoseStyles[] = {"None", "Axes", "Arrows", "bogus"};
const char* const kFloatProps[] = {"Line Width", "Alpha", "Length", "Radius", "Shaft Length",
                                   "Head Length", "Shaft Diameter", "Head Diameter"};
} // namespace

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv)
{
  setenv("QT_QPA_PLATFORM", "offscreen", 1);
  // rviz finds its icons as package://rviz/...; the package.xml is next to the harness binary
  // (/mayhem), so point rospack there unless the caller already did.
  {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0)
    {
      exe[n] = '\0';
      std::string dir(exe);
      dir = dir.substr(0, dir.rfind('/'));
      setenv("ROS_PACKAGE_PATH", dir.c_str(), 0);
      g_media = dir + "/ogre_media/models";
    }
  }
  static int qargc = 1;
  static char qname[] = "fuzz_path_display";
  static char* qargv[] = {qname, nullptr};
  g_app = new QApplication(qargc, qargv);

  // roscpp and rospack keep their logs and cache under $ROS_HOME (default ~/.ros); $HOME may not
  // exist or be writable, so use the scratch directory unless the caller set ROS_HOME.
  {
    const char* tmp = getenv("TMPDIR");
    std::string ros_home = std::string((tmp && *tmp) ? tmp : "/tmp") + "/fuzz_path_display_ros";
    setenv("ROS_HOME", ros_home.c_str(), 0);
  }
  ros::M_string remap;
  remap["__master"] = "http://127.0.0.1:1/";
  remap["__hostname"] = "127.0.0.1";
  ros::init(remap, "fuzz_path_display",
            ros::init_options::NoSigintHandler | ros::init_options::NoRosout |
                ros::init_options::AnonymousName);
  ros::master::setRetryTimeout(ros::WallDuration(0.2));
  ros::console::set_logger_level(ROSCONSOLE_DEFAULT_NAME, ros::console::levels::Fatal);

  Ogre::LogManager* log = new Ogre::LogManager();
  log->createLog("", true, false, true);
  Ogre::Root* root = new Ogre::Root("", "", "");
  new Ogre::DefaultHardwareBufferManager();
  Ogre::MaterialManager::getSingleton().initialise();
  // rviz's own shape meshes (rviz_cone.mesh, rviz_cylinder.mesh, ...) that Axes and Arrow draw with,
  // registered the way rviz::RenderSystem::setupResources does.
  Ogre::ResourceGroupManager::getSingleton().addResourceLocation(
      g_media, "FileSystem", Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
  Ogre::ResourceGroupManager::getSingleton().initialiseAllResourceGroups();
  g_scene = root->createSceneManager();

  g_frames = new rviz::FrameManager();
  g_frames->setFixedFrame("map");
  g_context = new FuzzContext(g_scene, g_frames);
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
  FuzzedDataProvider fdp(data, size);
  g_frames->update();

  auto* display = new FuzzPathDisplay();
  display->initialize(g_context);
  display->setName("Path");

  while (fdp.remaining_bytes() > 0)
  {
    switch (fdp.ConsumeIntegralInRange<int>(0, 5))
    {
    case 0:
      display->subProp("Line Style")->setValue(QString(fdp.PickValueInArray(kLineStyles)));
      break;
    case 1:
      display->subProp("Pose Style")->setValue(QString(fdp.PickValueInArray(kPoseStyles)));
      break;
    case 2:
      display->subProp("Buffer Length")->setValue(fdp.ConsumeIntegralInRange<int>(-2, 16));
      break;
    case 3:
      display->subProp(fdp.PickValueInArray(kFloatProps))->setValue(fdp.ConsumeFloatingPoint<float>());
      break;
    case 4:
      display->reset();
      break;
    default:
    {
      nav_msgs::Path::Ptr msg(new nav_msgs::Path);
      msg->header.frame_id = fdp.PickValueInArray(kFrames);
      msg->header.seq = fdp.ConsumeIntegral<uint32_t>();
      size_t n = fdp.ConsumeIntegralInRange<size_t>(0, 64);
      msg->poses.resize(n);
      // Coordinates are drawn from float range: rviz validates (and Ogre draws) in float precision,
      // so a double beyond FLT_MAX is always rejected by validateFloats before anything is drawn.
      for (auto& p : msg->poses)
      {
        p.header.frame_id = msg->header.frame_id;
        p.pose.position.x = fdp.ConsumeFloatingPoint<float>();
        p.pose.position.y = fdp.ConsumeFloatingPoint<float>();
        p.pose.position.z = fdp.ConsumeFloatingPoint<float>();
        p.pose.orientation.x = fdp.ConsumeFloatingPoint<float>();
        p.pose.orientation.y = fdp.ConsumeFloatingPoint<float>();
        p.pose.orientation.z = fdp.ConsumeFloatingPoint<float>();
        p.pose.orientation.w = fdp.ConsumeFloatingPoint<float>();
      }
      display->feed(msg);
      break;
    }
    }
    // Deliver the queued setStatus calls, as rviz's event loop does between messages.
    QCoreApplication::processEvents();
  }

  delete display;
  QCoreApplication::processEvents();
  return 0;
}
