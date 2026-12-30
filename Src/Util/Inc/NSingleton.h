#pragma once

namespace NoAdZip
{

// 앱 전역에 하나만 있는 객체의 공통 바탕 (CRTP).
//
//   class Foo : public QObject, public NSingleton<Foo> {   // QObject 는 꼭 첫 번째로
//       Q_OBJECT
//       friend class NSingleton<Foo>;
//   public:
//       void Bar();
//   private:
//       Foo() = default;   // GetInstance() 말고는 만들 수 없게 막는다
//   };
//
//   Foo::GetInstance().Bar();
template <typename T>
class NSingleton
{
public:
    static T& GetInstance()
    {
        // 첫 호출 때 만든다 (C++11 부터 초기화는 스레드 안전).
        // 일부러 지우지 않는다: 정적 객체는 QApplication 보다 늦게 소멸되므로
        // 그때 QObject 정리를 하면 죽을 수 있다. 앱이 끝날 때 OS 가 회수하게 둔다.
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
