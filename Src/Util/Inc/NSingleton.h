#pragma once

namespace NoAdZip
{

// Common base for objects that exist only once in the app (CRTP).
//
//   class Foo : public QObject, public NSingleton<Foo> {   // QObject must come first
//       Q_OBJECT
//       friend class NSingleton<Foo>;
//   public:
//       void Bar();
//   private:
//       Foo() = default;   // prevents creating it other than through GetInstance()
//   };
//
//   Foo::GetInstance().Bar();
template <typename T>
class NSingleton
{
public:
    static T& GetInstance()
    {
        // Created on the first call (initialization is thread-safe since C++11).
        // Never deleted on purpose: static objects are destroyed after QApplication, and
        // cleaning up a QObject at that point can crash. The OS reclaims the memory at exit.
        static T* inst = new T();
        return *inst;
    }

    NSingleton(const NSingleton&) = delete;
    NSingleton& operator=(const NSingleton&) = delete;

protected:
    NSingleton() = default;
    ~NSingleton() = default;
};

}
